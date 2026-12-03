// SPDX-License-Identifier: BSD-2-Clause
// The kernel on AArch64: takes the handoff, drops EL2, enables MMU with its own
// tables, configures GICv3 + virtual timer, builds domains and manifest grants,
// and shares the CPU between domains with parent-only kill and frame reclamation.
// Freestanding C23.
#include "../../runtime/bootimage/bootimage.h"
#include "../../runtime/handoff/handoff.h"
#include "../../runtime/manifest/manifest.h"
#include "../qk-core/qk_core.h"
#include "../qk-core/qk_ipc.h"
#include "../qk-core/qk_lease.h"

extern const Manifest MANIFEST;
extern void run_user(void);
extern const uint8_t vectors[];

static constexpr uint64_t UART = 0x0900'0000ULL;
static constexpr uint64_t SPAN = 2ULL << 20;

static constexpr size_t SP = 31;
static constexpr size_t PC = 32;
static constexpr size_t PSTATE = 33;
static constexpr size_t FRAME_WORDS = 102;

// The compiler emits calls to these, and nothing else declares them.
void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
void *memmove(void *dst, const void *src, size_t n);
// Entered from entry.S.
[[noreturn]] void kmain(const uint8_t *at);
[[noreturn]] void kernel_trap(uint64_t vector);
uint64_t el0_trap(void);
uint64_t el0_irq(void);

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
    while (*a && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

alignas(16) uint64_t FRAME[FRAME_WORDS];
uint64_t KERNEL_SP;

enum EndKind : uint8_t {
    END_EXIT = 0,
    END_KILLED,
    END_KILLED_BY_PARENT,
    END_PREEMPTED,
    END_BLOCKED,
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
    uint64_t slices;
    uint64_t used;
    bool reported;
} ArchDomain;

static QkDomainTable g_doms;
static QkIpc g_ipc;
static QkLeaseGraph g_leases;
static QkQueue g_queue;
static ArchDomain g_arch[QK_MAX_DOMAINS];

typedef struct {
    uint16_t dom;
    uint64_t va;
    uint64_t pa;
} WinMap;
static WinMap g_win_maps[QK_MAX_WINDOWS];
static uint64_t g_mem_pa[QK_MAX_MEMS];
static uint16_t g_cur_dom;
static End g_outcome;
static uint32_t g_level;
static QkFrames g_frames;
static uint64_t g_kernel_root;
static uint64_t g_floor;
static uint64_t g_reclaimed_pages;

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
    if (g_level == 2) __asm__ volatile("smc #0" ::"r"(x0));
    else __asm__ volatile("hvc #0" ::"r"(x0));
    while (true) __asm__ volatile("wfe");
}

[[noreturn]] static void die(const char *why) {
    put("\r\nQK-PANIC ");
    put(why);
    put("\r\n");
    power_off();
}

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

static void hal_win_map(void *ctx, uint8_t w) {
    (void)ctx;
    WinMap *m = &g_win_maps[w];
    if (m->va != 0 && m->dom < g_doms.cap_domains && g_arch[m->dom].root != 0) {
        (void)qk_mmu_map(g_arch[m->dom].root, m->va, m->pa, QK_ACCESS_USER_DEVICE, &RAM, &g_frames);
    }
}
static void hal_win_unmap(void *ctx, uint8_t w) {
    (void)ctx;
    WinMap *m = &g_win_maps[w];
    if (m->va != 0 && m->dom < g_doms.cap_domains && g_arch[m->dom].root != 0) {
        (void)qk_mmu_unmap(g_arch[m->dom].root, m->va, &RAM, nullptr);
        __asm__ volatile("dsb ishst\ntlbi vmalle1\ndsb nsh\nisb" ::: "memory");
    }
}
static bool hal_always_true(void *ctx, uint8_t idx) {
    (void)ctx;
    (void)idx;
    return true;
}
static void hal_free_mem(void *ctx, uint8_t m) {
    (void)ctx;
    if (g_mem_pa[m] != 0) {
        qk_frames_put(&g_frames, &RAM, g_mem_pa[m]);
        g_mem_pa[m] = 0;
    }
}

static const QkLeaseHal LEASE_HAL = {
    .ctx = nullptr,
    .map = hal_win_map,
    .unmap = hal_win_unmap,
    .tlb_clean = hal_always_true,
    .stream_drained = hal_always_true,
    .peer_stopped = hal_always_true,
    .free_mem = hal_free_mem,
};

static void report_domain(uint16_t d, End end) {
    ArchDomain *s = &g_arch[d];
    if (s->reported) return;
    s->reported = true;
    put("QK-DOMAIN ");
    put(s->name ? s->name : "?");
    switch (end.kind) {
    case END_EXIT:
        field("exit", end.val);
        break;
    case END_KILLED:
        put(" killed=");
        put(end.why);
        field("at", end.val);
        break;
    case END_KILLED_BY_PARENT:
        put(" killed=parent");
        break;
    case END_PREEMPTED:
    case END_BLOCKED:
        put(" running");
        break;
    }
    field("slices", s->slices);
    field("used", s->used);
    put("\r\n");
}

static void reclaim_domain_space(uint16_t d) {
    if (g_arch[d].root != 0) {
        uint64_t before = qk_frames_left(&g_frames);
        qk_mmu_destroy_user(g_arch[d].root, g_floor, &RAM, &g_frames);
        g_arch[d].root = 0;
        g_reclaimed_pages += qk_frames_left(&g_frames) - before;
    }
}

static void wake_ready_ipc_domains(void) {
    for (uint16_t d = 0; d < g_doms.cap_domains; ++d) {
        if (g_doms.domains[d].life != QK_LIFE_ALIVE) continue;
        if (g_ipc.thr[d] == QK_THR_ANSWERED_OK || g_ipc.thr[d] == QK_THR_ANSWERED_GONE) {
            bool ok = false;
            uint64_t val = 0;
            uint32_t gslot = QK_NO_GIFT;
            if (qk_ipc_call_returned(&g_ipc, d, &ok, &val, &gslot) == QK_IPC_OK) {
                g_arch[d].frame[0] = ok ? val : QK_REFUSED;
                g_arch[d].frame[1] = (uint64_t)gslot;
                (void)qk_queue_add(&g_queue, d);
            }
        } else if (g_ipc.thr[d] == QK_THR_WOKEN) {
            bool got = false;
            uint64_t key = 0;
            if (qk_ipc_wait_resume(&g_ipc, d, &got, &key) == QK_IPC_OK) {
                g_arch[d].frame[0] = got ? key : QK_REFUSED;
                (void)qk_queue_add(&g_queue, d);
            }
        }
    }
}

static void drain_dying_domains(void) {
    uint16_t fin = UINT16_MAX;
    // qk_ipc_reap closes a dying domain's capabilities before its table is wiped.
    while (qk_ipc_reap(&g_ipc, &fin)) {
        if (fin != UINT16_MAX) {
            qk_lease_domain_died(&g_leases, fin);
            while (qk_lease_advance(&g_leases, &LEASE_HAL)) {}
            if (!g_arch[fin].reported) {
                report_domain(fin, (End){ END_KILLED_BY_PARENT, nullptr, 0 });
            }
            reclaim_domain_space(fin);
        }
    }
    wake_ready_ipc_domains();
}

uint64_t el0_trap(void) {
    uint64_t esr = 0, far = 0;
    __asm__ volatile("mrs %0, esr_el1\nmrs %1, far_el1" : "=r"(esr), "=r"(far));
    QkTrap trap = qk_sys_classify(esr);
    switch (trap.kind) {
    case QK_TRAP_CALL: break;
    case QK_TRAP_INSTRUCTION: g_outcome = (End){ END_KILLED, "instruction", far }; return 0;
    case QK_TRAP_DATA: g_outcome = (End){ END_KILLED, "data", far }; return 0;
    case QK_TRAP_PC: g_outcome = (End){ END_KILLED, "pc", far }; return 0;
    case QK_TRAP_SP: g_outcome = (End){ END_KILLED, "sp", far }; return 0;
    case QK_TRAP_ILLEGAL: g_outcome = (End){ END_KILLED, "illegal", far }; return 0;
    case QK_TRAP_OTHER: g_outcome = (End){ END_KILLED, "other", esr }; return 0;
    }

    QkCall call = qk_sys_decode(FRAME[8], FRAME[0], FRAME[1], FRAME[2]);
    uint64_t result = QK_REFUSED;
    switch (call.kind) {
    case QK_CALL_EXIT:
        g_outcome = (End){ END_EXIT, nullptr, call.a };
        return 0;
    case QK_CALL_DEBUG:
        if (call.b > QK_DEBUG_MAX) {
            result = QK_REFUSED;
        } else {
            uint8_t buf[QK_DEBUG_MAX];
            size_t len = (size_t)call.b;
            if (qk_mmu_copy_from_user(g_arch[g_cur_dom].root, call.a, buf, len, &RAM)) {
                put("[");
                put(g_arch[g_cur_dom].name);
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
    case QK_CALL_KILL:
        if (call.a < QK_MAX_SLOTS) {
            QkCap cap = g_doms.domains[g_cur_dom].caps[(size_t)call.a];
            if (cap.kind == QK_CAP_CHILD &&
                qk_domains_kill(&g_doms, cap.target, g_cur_dom) == QK_DOM_OK) {
                drain_dying_domains();
                result = 0;
            }
        }
        break;
    case QK_CALL_CLOSE:
        if (call.a < QK_MAX_SLOTS &&
            qk_ipc_close_cap(&g_ipc, g_cur_dom, (uint32_t)call.a) == QK_IPC_OK) {
            wake_ready_ipc_domains();
            result = 0;
        }
        break;
    case QK_CALL_CALL: {
        enum QkIpcErr e = qk_ipc_call(&g_ipc, g_cur_dom, (uint32_t)call.a, call.b, (uint32_t)call.c);
        if (e == QK_IPC_OK) {
            wake_ready_ipc_domains();
            g_outcome = (End){ END_BLOCKED, nullptr, 0 };
            return 0;
        }
        result = QK_REFUSED;
        break;
    }
    case QK_CALL_TRY_RECV: {
        uint16_t from = 0;
        uint64_t arg = 0;
        uint32_t gslot = QK_NO_GIFT;
        if (qk_ipc_try_recv(&g_ipc, g_cur_dom, (uint32_t)call.a, &from, &arg, &gslot) == QK_IPC_OK) {
            FRAME[1] = arg;
            FRAME[2] = (uint64_t)gslot;
            result = (uint64_t)from;
        } else {
            result = QK_REFUSED;
        }
        break;
    }
    case QK_CALL_REPLY: {
        if (qk_ipc_reply(&g_ipc, g_cur_dom, (uint32_t)call.a, call.b, (uint32_t)call.c) == QK_IPC_OK) {
            wake_ready_ipc_domains();
            result = 0;
        } else {
            result = QK_REFUSED;
        }
        break;
    }
    case QK_CALL_SIGNAL_RAISE:
        if (qk_ipc_raise(&g_ipc, g_cur_dom, (uint32_t)call.a) == QK_IPC_OK) {
            wake_ready_ipc_domains();
            result = 0;
        }
        break;
    case QK_CALL_WS_WATCH:
        if (qk_ipc_watch(&g_ipc, g_cur_dom, (uint32_t)call.a, (uint32_t)call.b, call.c) == QK_IPC_OK) {
            result = 0;
        }
        break;
    case QK_CALL_WS_UNWATCH:
        if (qk_ipc_unwatch(&g_ipc, g_cur_dom, (uint32_t)call.a, call.b) == QK_IPC_OK) {
            result = 0;
        }
        break;
    case QK_CALL_WS_WAIT: {
        bool got = false;
        uint64_t key = 0;
        if (qk_ipc_wait(&g_ipc, g_cur_dom, (uint32_t)call.a, call.b, &got, &key) == QK_IPC_OK) {
            if (got) {
                result = key;
            } else {
                g_outcome = (End){ END_BLOCKED, nullptr, 0 };
                return 0;
            }
        }
        break;
    }
    case QK_CALL_LEASE_END:
        if (call.a < QK_MAX_SLOTS) {
            QkCap c = g_doms.domains[g_cur_dom].caps[(size_t)call.a];
            if (c.kind == QK_CAP_LEASE &&
                qk_lease_end(&g_leases, (uint8_t)c.target.index, g_cur_dom) == QK_LE_OK) {
                while (qk_lease_advance(&g_leases, &LEASE_HAL)) {}
                result = 0;
            }
        }
        break;
    case QK_CALL_LEASE_RELEASE:
        if (call.a < QK_MAX_SLOTS) {
            QkCap c = g_doms.domains[g_cur_dom].caps[(size_t)call.a];
            if (c.kind == QK_CAP_LEASE &&
                qk_lease_release(&g_leases, (uint8_t)c.target.index, g_cur_dom) == QK_LE_OK) {
                while (qk_lease_advance(&g_leases, &LEASE_HAL)) {}
                result = 0;
            }
        }
        break;
    case QK_CALL_LEASE_DONE:
        if (call.a < QK_MAX_SLOTS) {
            QkCap c = g_doms.domains[g_cur_dom].caps[(size_t)call.a];
            if (c.kind == QK_CAP_LEASE &&
                qk_lease_provider_done(&g_leases, (uint8_t)c.target.index, g_cur_dom, call.b != 0, &LEASE_HAL) == QK_LE_OK) {
                while (qk_lease_advance(&g_leases, &LEASE_HAL)) {}
                result = 0;
            }
        }
        break;
    case QK_CALL_UNKNOWN:
        result = QK_REFUSED;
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
        __asm__ volatile("msr cntv_ctl_el0, xzr\nisb\nmsr icc_eoir1_el1, %0" ::"r"(id));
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
        "isb" ::"r"(root) : "memory");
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
        "isb\nic iallu\ndsb nsh\nisb" ::"r"(vbar),
        "r"(mair), "r"(tcr), "r"(root), "r"(sctlr) : "memory");
}

static inline uint32_t read32(uint64_t at) { return *(volatile const uint32_t *)(uintptr_t)at; }
static inline void write32(uint64_t at, uint32_t v) { *(volatile uint32_t *)(uintptr_t)at = v; }
static void settled(uint64_t dist) {
    while ((read32(dist) & (1u << 31)) != 0) {}
}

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
    __asm__ volatile("msr cntkctl_el1, %0\nmsr icc_ctlr_el1, %1" ::"r"(0x303ULL), "r"(2ULL));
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
        : "=&r"(tmp));
    __asm__ volatile("msr cntkctl_el1, %0" ::"r"(2ULL));
}

static uint64_t now_ticks(void) {
    uint64_t t = 0;
    __asm__ volatile("isb\nmrs %0, cntvct_el0" : "=r"(t));
    return t;
}

static void arm_timer(uint64_t at) {
    __asm__ volatile("msr cntv_cval_el0, %0\nmsr cntv_ctl_el0, %1\nisb" ::"r"(at), "r"(1ULL));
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

// Wakes each domain whose wait has run out. Says whether any is still waiting on a
// deadline, so the caller knows time alone can still make something runnable.
static bool expire_waits(uint64_t now) {
    bool sleepers = false;
    for (size_t i = 0; i < g_doms.cap_domains; ++i) {
        uint16_t d = (uint16_t)i;
        if (g_doms.domains[d].life != QK_LIFE_ALIVE || g_ipc.thr[d] != QK_THR_PARKED) continue;
        if (g_ipc.thr_deadline[d] == 0) continue;
        if (now >= g_ipc.thr_deadline[d] && qk_ipc_wait_timeout(&g_ipc, d) == QK_IPC_OK) {
            g_arch[d].frame[0] = QK_REFUSED;
            (void)qk_queue_add(&g_queue, d);
        } else {
            sleepers = true;
        }
    }
    return sleepers;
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

    qk_frames_init(&g_frames);
    for (size_t i = 0; i < h.count; ++i) {
        HoRegion r = ho_region_at(&h, i);
        if (r.kind == HO_KIND_FREE) qk_frames_add(&g_frames, r.base, r.len);
    }
    if (qk_mmu_new_root(&RAM, &g_frames, &g_kernel_root) != QK_MMU_OK) die("no memory");
    for (size_t i = 0; i < kernel.count; ++i) {
        BiSegment s = bi_image_segment(&kernel, i);
        enum QkAccess a = (s.flags & BI_EXEC)    ? QK_ACCESS_KERNEL_RX
                          : (s.flags & BI_WRITE) ? QK_ACCESS_KERNEL_RW
                                                 : QK_ACCESS_KERNEL_RO;
        uint64_t len = (s.mem_len + QK_PAGE - 1) & ~(QK_PAGE - 1);
        map_range(g_kernel_root, s.va, len, a, &g_frames);
    }
    for (size_t i = 0; i < h.count; ++i) {
        HoRegion r = ho_region_at(&h, i);
        enum QkAccess a = QK_ACCESS_KERNEL_RO;
        switch (r.kind) {
        case HO_KIND_FREE:
        case HO_KIND_STACK: a = QK_ACCESS_KERNEL_RW; break;
        case HO_KIND_BUNDLE:
        case HO_KIND_HANDOFF:
        case HO_KIND_TABLES: a = QK_ACCESS_KERNEL_RO; break;
        case HO_KIND_KERNEL:
        case HO_KIND_RESERVED:
        case HO_KIND_RUNTIME:
        case HO_KIND_UNUSABLE: continue;
        }
        map_range(g_kernel_root, r.base, r.len, a, &g_frames);
    }
    map_range(g_kernel_root, UART, QK_PAGE, QK_ACCESS_DEVICE, &g_frames);
    const ManInstance *dist = find_instance("gic_dist");
    const ManInstance *redist = find_instance("gic_redist");
    if (!dist || !redist) die("no GIC in the manifest");
    map_range(g_kernel_root, dist->base, dist->size, QK_ACCESS_DEVICE, &g_frames);
    map_range(g_kernel_root, redist->base, redist->size, QK_ACCESS_DEVICE, &g_frames);
    enable_mmu(g_kernel_root);

    uint64_t hz = 0, pfr0 = 0;
    __asm__ volatile("mrs %0, cntfrq_el0\nmrs %1, id_aa64pfr0_el1" : "=r"(hz), "=r"(pfr0));
    uint64_t slice = 0;
    if (!qk_sched_slice(hz, &slice)) die("no counter frequency");
    put("\r\nQK-BOOT");
    field("el", (uint64_t)h.level);
    field("domains", (uint64_t)MANIFEST.domains_len);
    field("free", qk_frames_left(&g_frames));
    field("hz", hz);
    field("slice", slice);
    put("\r\n");
    if (((pfr0 >> 24) & 0xfu) == 0) die("no GICv3 system registers");
    start_gic(dist->base, redist->base, redist->size);

    uint64_t low = UART < dist->base ? UART : dist->base;
    g_floor = low & ~(SPAN - 1);
    // Domains live below the floor in tables of their own; above it they share the
    // kernel's. Kernel memory below it would be shared with, and freed by, a domain.
    for (size_t i = 0; i < h.count; ++i) {
        HoRegion r = ho_region_at(&h, i);
        if (r.kind != HO_KIND_RESERVED && r.kind != HO_KIND_RUNTIME && r.kind != HO_KIND_UNUSABLE && r.base < g_floor) {
            die("kernel memory below the domains' floor");
        }
    }

    // Build domain hierarchy and budgets from MANIFEST.domains (parents first).
    if (MANIFEST.domains_len > QK_MAX_DOMAINS) die("more domains than slots");
    qk_domains_init(&g_doms, QK_MAX_DOMAINS, QK_MAX_PINS, (uint32_t)manifest_total_budget(&MANIFEST));
    qk_ipc_init(&g_ipc, &g_doms, QK_MAX_OBJECTS, QK_MAX_SLOTS);
    qk_lease_init(&g_leases);
    qk_queue_init(&g_queue, QK_MAX_DOMAINS);

    // Mint root supply leases from MANIFEST.supplies.
    if (MANIFEST.supplies_len > QK_MAX_LEASES) die("more supplies than leases");
    for (size_t s = 0; s < MANIFEST.supplies_len; ++s) {
        const ManSupply *sup = &MANIFEST.supplies[s];
        uint8_t pars[QK_LEASE_PARENTS] = { QK_NO_LEASE, QK_NO_LEASE, QK_NO_LEASE, QK_NO_LEASE };
        for (size_t p = 0; p < sup->under_len && p < QK_LEASE_PARENTS; ++p) pars[p] = (uint8_t)sup->under[p];
        // A supply nobody provides is a bundle: no provider will ever say it is done.
        uint16_t prov = (sup->by == MAN_NONE) ? QK_DOM_NONE : sup->by;
        if (qk_lease_mint(&g_leases, (uint8_t)s, prov, QK_DOM_KERNEL, pars) != QK_LE_OK) die("a supply lease won't mint");
    }

    for (size_t i = 0; i < MANIFEST.domains_len; ++i) {
        const ManDomain *d = &MANIFEST.domains[i];
        uint16_t slot_id = QK_ROOT_DOMAIN;
        if (i > 0) {
            QkHandle hcap = {};
            if (qk_domains_create(&g_doms, d->parent, d->budget, &hcap) != QK_DOM_OK || hcap.index != i) {
                die("domain create failed");
            }
            slot_id = hcap.index;
        }
        g_arch[slot_id].name = d->name;
        if (!d->image) continue;
        BiImage prog = {};
        if (!bi_bundle_find_cstr(&bundle, d->image, &prog)) die("an image went missing");
        uint64_t user = 0;
        if (qk_mmu_clone_root(g_kernel_root, &RAM, &g_frames, &user) != QK_MMU_OK) die("no memory for a domain");
        QkStart st = {};
        if (qk_load(&prog, user, g_floor, &RAM, &g_frames, &st) != QK_LOAD_OK) die("a program won't load");
        ArchDomain *s = &g_arch[slot_id];
        memset(s, 0, sizeof(*s));
        s->root = user;
        s->name = d->name;
        s->frame[SP] = st.sp;
        s->frame[PC] = st.pc;
        s->frame[PSTATE] = 0;
        if (!qk_queue_add(&g_queue, slot_id)) die("the run queue refused a domain");
    }

    // Create kernel Endpoint objects for MANIFEST.endpoints.
    QkHandle ep_handles[QK_MAX_OBJECTS];
    for (size_t e = 0; e < MANIFEST.endpoints_len; ++e) {
        uint16_t srv = QK_ROOT_DOMAIN;
        for (size_t gi = 0; gi < MANIFEST.grants_len; ++gi) {
            if (MANIFEST.grants[gi].what.kind == MAN_WHAT_SERVER &&
                MANIFEST.grants[gi].what.server == (uint16_t)e) {
                srv = MANIFEST.grants[gi].domain;
                break;
            }
        }
        if (!qk_ipc_new_endpoint(&g_ipc, srv, &ep_handles[e])) die("endpoint alloc failed");
    }

    // Install MANIFEST.grants into each domain's capability table.
    for (size_t i = 0; i < MANIFEST.grants_len; ++i) {
        const ManGrant *g = &MANIFEST.grants[i];
        bool ok_grant = true;
        QkCap cap = {};
        switch (g->what.kind) {
        case MAN_WHAT_OWN:
            cap = (QkCap){
                .kind = QK_CAP_OWN,
                .flags = g->what.own.spawn ? QK_CAP_FLAG_SPAWN : 0,
                .target = { g->domain, g_doms.domains[g->domain].generation },
            };
            ok_grant = qk_domain_grant(&g_doms, g->domain, g->slot, cap);
            break;
        case MAN_WHAT_CHILD:
            cap = (QkCap){
                .kind = QK_CAP_CHILD,
                .target = { g->what.child, g_doms.domains[g->what.child].generation },
            };
            ok_grant = qk_domain_grant(&g_doms, g->domain, g->slot, cap);
            break;
        case MAN_WHAT_SERVER:
            ok_grant = qk_ipc_grant_server(&g_ipc, g->domain, g->slot, ep_handles[g->what.server]);
            break;
        case MAN_WHAT_CLIENT:
            ok_grant = qk_ipc_grant_client(&g_ipc, g->domain, g->slot, ep_handles[g->what.client], (uint64_t)g->domain);
            break;
        case MAN_WHAT_PORT:
        case MAN_WHAT_MEMORY:
        case MAN_WHAT_BUFFER:
        case MAN_WHAT_RING:
        case MAN_WHAT_TRAP:
        case MAN_WHAT_WINDOW:
        case MAN_WHAT_RECEIVED:
            continue;
        }
        if (!ok_grant) die("manifest grant failed");
    }

    while (true) {
        // A wait's deadline is kept whatever else is running.
        bool sleepers = expire_waits(now_ticks());
        size_t idx = 0;
        if (!qk_queue_next(&g_queue, &idx)) {
            if (!sleepers) break;
            __asm__ volatile("yield");
            continue;
        }
        uint16_t d = (uint16_t)idx;
        if (g_doms.domains[d].life != QK_LIFE_ALIVE) continue;
        ArchDomain *s = &g_arch[d];
        g_cur_dom = d;
        memcpy(FRAME, s->frame, sizeof(FRAME));
        switch_to(s->root);
        uint64_t began = now_ticks();
        arm_timer(began + slice);
        run_user();
        s->used += now_ticks() - began;
        ++s->slices;
        memcpy(s->frame, FRAME, sizeof(FRAME));
        if (g_outcome.kind == END_PREEMPTED) {
            if (g_doms.domains[d].life == QK_LIFE_ALIVE) {
                if (!qk_queue_add(&g_queue, d)) die("a domain was queued twice");
            }
        } else if (g_outcome.kind == END_BLOCKED) {
            // Domain parked in call/wait; stays off run queue until woken.
        } else {
            report_domain(d, g_outcome);
            switch_to(g_kernel_root);
            if (d != QK_ROOT_DOMAIN) {
                g_doms.domains[d].life = QK_LIFE_DYING;
                drain_dying_domains();
            } else {
                // Root is never freed, but what it held and served ends with it, and
                // whoever was waiting on it must hear.
                qk_ipc_domain_died(&g_ipc, d);
                qk_lease_domain_died(&g_leases, d);
                while (qk_lease_advance(&g_leases, &LEASE_HAL)) {}
                reclaim_domain_space(d);
                wake_ready_ipc_domains();
            }
        }
    }

    __asm__ volatile("msr cntv_ctl_el0, xzr\nisb");
    switch_to(g_kernel_root);
    put("QK-DONE");
    field("intact", bi_bundle_parse(image, (size_t)h.bundle_len, nullptr) == BI_OK ? 1u : 0u);
    field("reclaimed", g_reclaimed_pages);
    field("free", qk_frames_left(&g_frames));
    put("\r\n");
    power_off();
}
