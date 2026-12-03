// SPDX-License-Identifier: BSD-2-Clause
// The kernel on AArch64: takes the handoff, drops EL2, enables MMU with its own
// tables, configures GICv3 + virtual timer, and shares the CPU between domains.
// Freestanding C23.
#include "../../runtime/bootimage/bootimage.h"
#include "../../runtime/handoff/handoff.h"
#include "../../runtime/manifest/manifest.h"
#include "../qk-core/qk_core.h"

extern const Manifest MANIFEST;
extern void run_user(void);
extern const uint8_t vectors[];

static constexpr uint64_t UART = 0x0900'0000ULL;
static constexpr uint64_t SPAN = 2ULL << 20;

static constexpr size_t SP = 31;
static constexpr size_t PC = 32;
static constexpr size_t PSTATE = 33;
static constexpr size_t FRAME_WORDS = 102;
static constexpr size_t MOST = 32;

// Compiler-generated freestanding helpers.
void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = dst;
    const uint8_t *s = src;
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
    return dst;
}

void *memset(void *dst, int c, size_t n) {
    uint8_t *d = dst;
    for (size_t i = 0; i < n; ++i) d[i] = (uint8_t)c;
    return dst;
}

void *memmove(void *dst, const void *src, size_t n) {
    uint8_t *d = dst;
    const uint8_t *s = src;
    if (d < s) {
        for (size_t i = 0; i < n; ++i) d[i] = s[i];
    } else {
        for (size_t i = n; i > 0; --i) d[i - 1] = s[i - 1];
    }
    return dst;
}

static bool str_eq(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

alignas(16) uint64_t FRAME[FRAME_WORDS];
uint64_t KERNEL_SP;

enum EndKind : uint8_t {
    END_EXIT = 0,
    END_KILLED,
    END_PREEMPTED,
    END_STOP,
};

typedef struct {
    enum EndKind kind;
    const char *why;
    uint64_t val;
} End;

typedef struct {
    uint64_t frame[FRAME_WORDS];
    uint64_t root;
    const char *name;
    bool top;
    uint64_t slices;
    uint64_t used;
} Slot;

static uint64_t g_root;
static const char *g_name = "";
static bool g_top;
static uint64_t g_alive;
static End g_outcome;
static uint32_t g_level;
static Slot g_slots[MOST];

static inline void uart_putc(uint8_t c) {
    *(volatile uint32_t *)(uintptr_t)UART = (uint32_t)c;
}

static void put(const char *s) {
    while (*s) uart_putc((uint8_t)*s++);
}

static void hex(uint64_t v) {
    static const char HEX[] = "0123456789abcdef";
    put("0x");
    bool on = false;
    for (int i = 15; i >= 0; --i) {
        uint64_t d = (v >> (i * 4)) & 0xfu;
        if (d != 0 || on || i == 0) {
            on = true;
            uart_putc((uint8_t)HEX[d]);
        }
    }
}

static void field(const char *name, uint64_t v) {
    put(" ");
    put(name);
    put("=");
    hex(v);
}

[[noreturn]] static void power_off(void) {
    register uint64_t x0 __asm__("x0") = 0x8400'0008ULL;
    if (g_level == 2) __asm__ volatile("smc #0" :: "r"(x0));
    else __asm__ volatile("hvc #0" :: "r"(x0));
    while (true) __asm__ volatile("wfe");
}

[[noreturn]] static void die(const char *why) {
    put("\r\nQK-PANIC ");
    put(why);
    put("\r\n");
    power_off();
}

// Identity-mapped physical RAM implementation of QkPhys.
static uint64_t ram_read(void *ctx, uint64_t t, size_t i) {
    (void)ctx;
    return *((volatile const uint64_t *)(uintptr_t)t + i);
}
static void ram_write(void *ctx, uint64_t t, size_t i, uint64_t v) {
    (void)ctx;
    *((volatile uint64_t *)(uintptr_t)t + i) = v;
}
static void ram_zero(void *ctx, uint64_t page) {
    (void)ctx;
    memset((void *)(uintptr_t)page, 0, (size_t)QK_PAGE);
}
static void ram_put(void *ctx, uint64_t at, const uint8_t *bytes, size_t len) {
    (void)ctx;
    memcpy((void *)(uintptr_t)at, bytes, len);
}
static void ram_get(void *ctx, uint64_t at, uint8_t *out, size_t len) {
    (void)ctx;
    memcpy(out, (const void *)(uintptr_t)at, len);
}

static const QkPhys RAM = {
    .ctx = nullptr,
    .read = ram_read,
    .write = ram_write,
    .zero = ram_zero,
    .put = ram_put,
    .get = ram_get,
};

uint64_t el0_trap(void) {
    uint64_t esr = 0, far = 0;
    __asm__ volatile("mrs %0, esr_el1\nmrs %1, far_el1" : "=r"(esr), "=r"(far));
    QkTrap trap = qk_sys_classify(esr);
    switch (trap.kind) {
    case QK_TRAP_CALL: break;
    case QK_TRAP_INSTRUCTION: g_outcome = (End){ END_KILLED, "instruction", far }; return 0;
    case QK_TRAP_DATA:        g_outcome = (End){ END_KILLED, "data", far }; return 0;
    case QK_TRAP_PC:          g_outcome = (End){ END_KILLED, "pc", far }; return 0;
    case QK_TRAP_SP:          g_outcome = (End){ END_KILLED, "sp", far }; return 0;
    case QK_TRAP_ILLEGAL:     g_outcome = (End){ END_KILLED, "illegal", far }; return 0;
    case QK_TRAP_OTHER:       g_outcome = (End){ END_KILLED, "other", esr }; return 0;
    }

    QkCall call = qk_sys_decode(FRAME[8], FRAME[0], FRAME[1]);
    uint64_t result = QK_REFUSED;
    switch (call.kind) {
    case QK_CALL_EXIT:
        g_outcome = (End){ END_EXIT, nullptr, call.a };
        return 0;
    case QK_CALL_UNKNOWN:
        result = QK_REFUSED;
        break;
    case QK_CALL_STOP:
        if (!g_top) {
            result = QK_REFUSED;
        } else if (g_alive <= call.a) {
            g_outcome = (End){ END_STOP, nullptr, 0 };
            return 0;
        } else {
            result = g_alive;
        }
        break;
    case QK_CALL_DEBUG:
        if (call.b > QK_DEBUG_MAX) {
            result = QK_REFUSED;
        } else {
            uint8_t buf[QK_DEBUG_MAX];
            size_t len = (size_t)call.b;
            if (qk_mmu_copy_from_user(g_root, call.a, buf, len, &RAM)) {
                put("[");
                put(g_name);
                put("] ");
                for (size_t i = 0; i < len; ++i) {
                    uint8_t c = (buf[i] >= 0x20u && buf[i] <= 0x7eu) ? buf[i] : (uint8_t)'?';
                    uart_putc(c);
                }
                put("\r\n");
                result = 0;
            } else {
                result = QK_REFUSED;
            }
        }
        break;
    }
    FRAME[0] = result;
    return 1;
}

uint64_t el0_irq(void) {
    uint64_t id = 0;
    __asm__ volatile("mrs %0, icc_iar1_el1" : "=r"(id));
    QkIrq irq = qk_sys_interrupt((uint32_t)id);
    switch (irq.kind) {
    case QK_IRQ_SPURIOUS:
        return 1;
    case QK_IRQ_TIMER:
        __asm__ volatile("msr cntv_ctl_el0, xzr\nisb\nmsr icc_eoir1_el1, %0" :: "r"(id));
        g_outcome = (End){ END_PREEMPTED, nullptr, 0 };
        return 0;
    case QK_IRQ_OTHER:
        die("an interrupt nothing asked for");
    }
    return 0;
}

[[noreturn]] void kernel_trap(uint64_t vector) {
    uint64_t esr = 0, far = 0, elr = 0;
    __asm__ volatile("mrs %0, esr_el1\nmrs %1, far_el1\nmrs %2, elr_el1" : "=r"(esr), "=r"(far), "=r"(elr));
    put("\r\nQK-PANIC trap");
    field("vector", vector);
    field("esr", esr);
    field("far", far);
    field("elr", elr);
    put("\r\n");
    power_off();
}

static void switch_to(uint64_t root) {
    __asm__ volatile(
        "dsb ishst\n"
        "msr ttbr0_el1, %0\n"
        "isb\n"
        "tlbi vmalle1\n"
        "dsb nsh\n"
        "isb"
        :: "r"(root) : "memory"
    );
}

static void enable_mmu(uint64_t root) {
    uint64_t mmfr0 = 0;
    __asm__ volatile("mrs %0, id_aa64mmfr0_el1" : "=r"(mmfr0));
    uint64_t mair = 0xffULL;
    uint64_t tcr = 16ULL | (1ULL << 8) | (1ULL << 10) | (3ULL << 12) | (1ULL << 23) | ((mmfr0 & 7ULL) << 32);
    uint64_t sctlr = 0x30d0'0800ULL | 1ULL | (1ULL << 2) | (1ULL << 3) | (1ULL << 4) | (1ULL << 12) | (1ULL << 19);
    uint64_t vbar = (uint64_t)(uintptr_t)&vectors[0];
    __asm__ volatile(
        "msr vbar_el1, %0\n"
        "msr mair_el1, %1\n"
        "msr tcr_el1, %2\n"
        "msr ttbr0_el1, %3\n"
        "dsb sy\nisb\ntlbi vmalle1\ndsb nsh\nisb\n"
        "msr sctlr_el1, %4\n"
        "isb\nic iallu\ndsb nsh\nisb"
        :: "r"(vbar), "r"(mair), "r"(tcr), "r"(root), "r"(sctlr) : "memory"
    );
}

static inline uint32_t read32(uint64_t at) { return *(volatile const uint32_t *)(uintptr_t)at; }
static inline void write32(uint64_t at, uint32_t v) { *(volatile uint32_t *)(uintptr_t)at = v; }
static void settled(uint64_t dist) { while ((read32(dist) & (1u << 31)) != 0) {} }

static void start_gic(uint64_t dist, uint64_t redist, uint64_t len) {
    uint32_t ctlr = read32(dist);
    write32(dist, ctlr | (1u << 4));
    settled(dist);
    write32(dist, ctlr | (1u << 4) | 3u);
    settled(dist);

    uint64_t mpidr = 0;
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
    uint64_t me = (mpidr & 0xff'ffffULL) | (((mpidr >> 32) & 0xffULL) << 24);
    uint64_t rd = redist;
    while (true) {
        if (rd >= redist + len) die("no redistributor for this CPU");
        uint64_t typer = *(volatile const uint64_t *)(uintptr_t)(rd + 8);
        if ((typer >> 32) == me) break;
        if ((typer & (1ULL << 4)) != 0) die("no redistributor for this CPU");
        rd += (typer & 2ULL) ? 0x40000ULL : 0x20000ULL;
    }
    write32(rd + 0x14, read32(rd + 0x14) & ~2u);
    while ((read32(rd + 0x14) & 4u) != 0) {}

    uint64_t sgi = rd + 0x10000ULL;
    uint32_t bit = 1u << QK_TIMER_LINE;
#ifdef QK_SPOIL
    write32(sgi + 0x80, read32(sgi + 0x80) & ~bit);
    write32(sgi + 0xc04, read32(sgi + 0xc04) | (2u << ((QK_TIMER_LINE - 16) * 2)));
    *(volatile uint8_t *)(uintptr_t)(sgi + 0x400 + QK_TIMER_LINE) = 0xffu;
    __asm__ volatile("msr cntkctl_el1, %0\nmsr icc_ctlr_el1, %1" :: "r"(0x303ULL), "r"(2ULL));
#endif
    write32(sgi + 0x80, read32(sgi + 0x80) | bit);
    write32(sgi + 0xc04, read32(sgi + 0xc04) & ~(2u << ((QK_TIMER_LINE - 16) * 2)));
    *(volatile uint8_t *)(uintptr_t)(sgi + 0x400 + QK_TIMER_LINE) = 0x80u;
    write32(sgi + 0x100, bit);

    uint64_t tmp = 0;
    __asm__ volatile(
        "mrs %0, icc_sre_el1\n"
        "orr %0, %0, #1\n"
        "msr icc_sre_el1, %0\nisb\n"
        "mov %0, #0xff\n"
        "msr icc_pmr_el1, %0\n"
        "msr icc_bpr1_el1, xzr\n"
        "msr icc_ctlr_el1, xzr\n"
        "mov %0, #1\n"
        "msr icc_igrpen1_el1, %0\nisb"
        : "=&r"(tmp)
    );
    __asm__ volatile("msr cntkctl_el1, %0" :: "r"(2ULL));
}

static uint64_t now_ticks(void) {
    uint64_t t = 0;
    __asm__ volatile("isb\nmrs %0, cntvct_el0" : "=r"(t));
    return t;
}

static void arm_timer(uint64_t at) {
    __asm__ volatile("msr cntv_cval_el0, %0\nmsr cntv_ctl_el0, %1\nisb" :: "r"(at), "r"(1ULL));
}

static void report_domain(const Slot *s, End end) {
    put("QK-DOMAIN ");
    put(s->name);
    switch (end.kind) {
    case END_EXIT:
        field("exit", end.val);
        break;
    case END_KILLED:
        put(" killed=");
        put(end.why);
        field("at", end.val);
        break;
    case END_PREEMPTED:
        put(" running");
        break;
    case END_STOP:
        put(" stopped");
        break;
    }
    field("slices", s->slices);
    field("used", s->used);
    put("\r\n");
}

static void map_range(uint64_t root, uint64_t base, uint64_t len, enum QkAccess a, QkFrames *frames) {
    for (uint64_t p = base; p < base + len; p += QK_PAGE) {
        if (qk_mmu_map(root, p, p, a, &RAM, frames) != QK_MMU_OK) die("can't build the kernel's map");
    }
}

static const ManInstance *find_instance(const char *name) {
    for (size_t i = 0; i < MANIFEST.instances_len; ++i) {
        if (str_eq(MANIFEST.instances[i].name, name)) return &MANIFEST.instances[i];
    }
    return nullptr;
}

[[noreturn]] void kmain(const uint8_t *at) {
    size_t n = 0;
    if (ho_length_of(at, 16, &n) != HO_OK) die("no handoff");
    HoHandoff h = {};
    if (ho_parse(at, n, &h) != HO_OK) die("the handoff doesn't parse");
    g_level = h.level;

    const uint8_t *image = (const uint8_t *)(uintptr_t)h.bundle;
    BiBundle bundle = {};
    if (bi_bundle_parse(image, (size_t)h.bundle_len, &bundle) != BI_OK) die("the bundle didn't survive");
    if (bi_bundle_for_chip_cstr(&bundle, MANIFEST.chip) != BI_OK) die("a bundle for another chip");
    if (manifest_validate(&MANIFEST).kind != MAN_OK) die("the manifest doesn't check out");
    for (size_t i = 0; i < MANIFEST.domains_len; ++i) {
        if (MANIFEST.domains[i].image != nullptr && !bi_bundle_find_cstr(&bundle, MANIFEST.domains[i].image, nullptr)) {
            die("the bundle lacks an image");
        }
    }
    BiImage kernel = {};
    if (!bi_bundle_find_cstr(&bundle, "kernel", &kernel)) die("no kernel in the bundle");

    QkFrames frames = {};
    qk_frames_init(&frames);
    for (size_t i = 0; i < h.count; ++i) {
        HoRegion r = ho_region_at(&h, i);
        if (r.kind == HO_KIND_FREE) qk_frames_add(&frames, r.base, r.len);
    }
    uint64_t root = 0;
    if (qk_mmu_new_root(&RAM, &frames, &root) != QK_MMU_OK) die("no memory");
    for (size_t i = 0; i < kernel.count; ++i) {
        BiSegment s = bi_image_segment(&kernel, i);
        enum QkAccess a = (s.flags & BI_EXEC) ? QK_ACCESS_KERNEL_RX
                        : (s.flags & BI_WRITE) ? QK_ACCESS_KERNEL_RW
                        : QK_ACCESS_KERNEL_RO;
        uint64_t len = (s.mem_len + QK_PAGE - 1) & ~(QK_PAGE - 1);
        map_range(root, s.va, len, a, &frames);
    }
    for (size_t i = 0; i < h.count; ++i) {
        HoRegion r = ho_region_at(&h, i);
        enum QkAccess a = QK_ACCESS_KERNEL_RO;
        switch (r.kind) {
        case HO_KIND_FREE:
        case HO_KIND_STACK:   a = QK_ACCESS_KERNEL_RW; break;
        case HO_KIND_BUNDLE:
        case HO_KIND_HANDOFF:
        case HO_KIND_TABLES:  a = QK_ACCESS_KERNEL_RO; break;
        case HO_KIND_KERNEL:
        case HO_KIND_RESERVED:
        case HO_KIND_RUNTIME:
        case HO_KIND_UNUSABLE: continue;
        }
        map_range(root, r.base, r.len, a, &frames);
    }
    map_range(root, UART, QK_PAGE, QK_ACCESS_DEVICE, &frames);
    const ManInstance *dist = find_instance("gic_dist");
    const ManInstance *redist = find_instance("gic_redist");
    if (!dist || !redist) die("no GIC in the manifest");
    map_range(root, dist->base, dist->size, QK_ACCESS_DEVICE, &frames);
    map_range(root, redist->base, redist->size, QK_ACCESS_DEVICE, &frames);
    enable_mmu(root);

    uint64_t hz = 0, pfr0 = 0;
    __asm__ volatile("mrs %0, cntfrq_el0\nmrs %1, id_aa64pfr0_el1" : "=r"(hz), "=r"(pfr0));
    uint64_t slice = 0;
    if (!qk_sched_slice(hz, &slice)) die("no counter frequency");
    put("\r\nQK-BOOT");
    field("el", (uint64_t)h.level);
    field("domains", (uint64_t)MANIFEST.domains_len);
    field("free", qk_frames_left(&frames));
    field("hz", hz);
    field("slice", slice);
    put("\r\n");
    if (((pfr0 >> 24) & 0xfu) == 0) die("no GICv3 system registers");
    start_gic(dist->base, redist->base, redist->size);

    uint64_t low = UART < dist->base ? UART : dist->base;
    uint64_t floor = low & ~(SPAN - 1);
    QkQueue queue = {};
    qk_queue_init(&queue, MOST);
    size_t made = 0;

    for (size_t i = 0; i < MANIFEST.domains_len; ++i) {
        const ManDomain *d = &MANIFEST.domains[i];
        if (!d->image) continue;
        BiImage prog = {};
        if (!bi_bundle_find_cstr(&bundle, d->image, &prog)) die("an image went missing");
        uint64_t user = 0;
        if (qk_mmu_clone_root(root, &RAM, &frames, &user) != QK_MMU_OK) die("no memory for a domain");
        QkStart st = {};
        if (qk_load(&prog, user, floor, &RAM, &frames, &st) != QK_LOAD_OK) die("a program won't load");
        if (made == MOST) die("more domains than slots");
        Slot *s = &g_slots[made];
        memset(s, 0, sizeof(*s));
        s->root = user;
        s->name = d->name;
        s->top = (d->parent == MAN_NONE);
        s->frame[SP] = st.sp;
        s->frame[PC] = st.pc;
        s->frame[PSTATE] = 0;
        if (!qk_queue_add(&queue, made)) die("the run queue refused a domain");
        ++made;
    }

    size_t idx = 0;
    while (qk_queue_next(&queue, &idx)) {
        Slot *s = &g_slots[idx];
        g_root = s->root;
        g_name = s->name;
        g_top = s->top;
        g_alive = (uint64_t)queue.len + 1;
        memcpy(FRAME, s->frame, sizeof(FRAME));
        switch_to(s->root);
        uint64_t began = now_ticks();
        arm_timer(began + slice);
        run_user();
        s->used += now_ticks() - began;
        ++s->slices;
        memcpy(s->frame, FRAME, sizeof(FRAME));
        if (g_outcome.kind == END_PREEMPTED) {
            if (!qk_queue_add(&queue, idx)) die("a domain was queued twice");
        } else if (g_outcome.kind == END_STOP) {
            report_domain(s, g_outcome);
            break;
        } else {
            report_domain(s, g_outcome);
        }
    }

    __asm__ volatile("msr cntv_ctl_el0, xzr\nisb");
    switch_to(root);
    while (qk_queue_next(&queue, &idx)) {
        report_domain(&g_slots[idx], (End){ END_PREEMPTED, nullptr, 0 });
    }
    put("QK-DONE");
    field("intact", bi_bundle_parse(image, (size_t)h.bundle_len, nullptr) == BI_OK ? 1u : 0u);
    put("\r\n");
    power_off();
}
