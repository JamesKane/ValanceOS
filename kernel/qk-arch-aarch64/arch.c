// SPDX-License-Identifier: BSD-2-Clause
// AArch64 hardware backend implementing kernel/qk-core/qk_arch.h.
// PL011 UART, PSCI, Stage 1 MMU, GICv3 + virtual timer, ESR_EL1 decode, EL0 ctx.
// Freestanding C23.
#include "../../runtime/manifest/manifest.h"
#include "../qk-core/qk_arch.h"
#include "../qk-core/qk_core.h"
#include "aarch64.h"

extern const Manifest MANIFEST;
extern void run_user(void);
extern const uint8_t vectors[];
void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);

static constexpr uint64_t UART = 0x0900'0000ULL;

static constexpr size_t SP = 31;
static constexpr size_t PC = 32;
static constexpr size_t PSTATE = 33;
static constexpr size_t FRAME_WORDS = 102;

alignas(16) uint64_t FRAME[FRAME_WORDS];
uint64_t KERNEL_SP;

// Entered from entry.S.
[[noreturn]] void kernel_trap(uint64_t vector);
uint64_t el0_trap(void);
uint64_t el0_irq(void);

static bool str_eq(const char *a, const char *b) {
    while (*a && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

static const ManInstance *find_instance(const char *name) {
    for (size_t i = 0; i < MANIFEST.instances_len; ++i) {
        if (str_eq(MANIFEST.instances[i].name, name)) return &MANIFEST.instances[i];
    }
    return nullptr;
}

void qk_arch_putc(uint8_t c) {
    *(volatile uint32_t *)(uintptr_t)UART = (uint32_t)c;
}

#ifdef QK_QEMU_EXIT
// Test builds only, and only under a QEMU started with semihosting on. PSCI's power
// off carries no status, so a panic ends QEMU through semihosting instead, with a
// status of its own. SYS_EXIT_EXTENDED takes a reason and a status.
static void qemu_exit_panic(void) {
    static constexpr uint64_t SYS_EXIT_EXTENDED = 0x20;
    static constexpr uint64_t APPLICATION_EXIT = 0x2'0026;
    static constexpr uint64_t PANIC_STATUS = 3; // QEMU's own failures exit 1
    static volatile uint64_t block[2] = { APPLICATION_EXIT, PANIC_STATUS };
    static bool tried;
    // With semihosting off the HLT is an undefined instruction. Once the kernel's
    // vectors are in, that trap panics again, and the second time through goes straight
    // to PSCI. Before then the machine hangs until the harness stops it.
    if (tried) return;
    tried = true;
    register uint64_t x0 __asm__("x0") = SYS_EXIT_EXTENDED;
    register uint64_t x1 __asm__("x1") = (uint64_t)(uintptr_t)block;
    __asm__ volatile("hlt #0xf000" : "+r"(x0) : "r"(x1) : "memory");
}
#endif

[[noreturn]] void qk_arch_power_off(uint32_t level, bool panic) {
#ifdef QK_QEMU_EXIT
    if (panic) qemu_exit_panic();
#else
    (void)panic;
#endif
    register uint64_t x0 __asm__("x0") = 0x8400'0008ULL;
    if (level == 2) __asm__ volatile("smc #0" ::"r"(x0));
    else __asm__ volatile("hvc #0" ::"r"(x0));
    while (true) __asm__ volatile("wfe");
}

static void map_dev(uint64_t root, uint64_t base, uint64_t len, const QkPhys *phys, QkFrames *frames) {
    for (uint64_t p = base; p < base + len; p += QK_PAGE) {
        if (qk_mmu_map(root, p, p, QK_ACCESS_DEVICE, phys, frames) != QK_MMU_OK) {
            qk_rt_die("can't build the kernel's map");
        }
    }
}

uint64_t qk_arch_map_devices(uint64_t kernel_root, const QkPhys *phys, QkFrames *frames) {
    map_dev(kernel_root, UART, QK_PAGE, phys, frames);
    const ManInstance *dist = find_instance("gic_dist");
    const ManInstance *redist = find_instance("gic_redist");
    if (!dist || !redist) qk_rt_die("no GIC in the manifest");
    map_dev(kernel_root, dist->base, dist->size, phys, frames);
    map_dev(kernel_root, redist->base, redist->size, phys, frames);
    return UART < dist->base ? UART : dist->base;
}

void qk_arch_enable_mmu(uint64_t root) {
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

void qk_arch_switch_root(uint64_t root) {
    __asm__ volatile(
        "dsb ishst\n"
        "msr ttbr0_el1, %0\n"
        "isb\n"
        "tlbi vmalle1\n"
        "dsb nsh\n"
        "isb" ::"r"(root) : "memory");
}

void qk_arch_flush_tlb(void) {
    __asm__ volatile("dsb ishst\ntlbi vmalle1\ndsb nsh\nisb" ::: "memory");
}

uint64_t qk_arch_counter_hz(void) {
    uint64_t hz = 0;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(hz));
    return hz;
}

static inline uint32_t read32(uint64_t at) { return *(volatile const uint32_t *)(uintptr_t)at; }
static inline void write32(uint64_t at, uint32_t v) { *(volatile uint32_t *)(uintptr_t)at = v; }
static void settled(uint64_t dist) {
    while ((read32(dist) & (1u << 31)) != 0) {}
}

void qk_arch_init_irq(void) {
    uint64_t pfr0 = 0;
    __asm__ volatile("mrs %0, id_aa64pfr0_el1" : "=r"(pfr0));
    if (((pfr0 >> 24) & 0xfu) == 0) qk_rt_die("no GICv3 system registers");

    const ManInstance *dist_i = find_instance("gic_dist");
    const ManInstance *redist_i = find_instance("gic_redist");
    if (!dist_i || !redist_i) qk_rt_die("no GIC in the manifest");
    uint64_t dist = dist_i->base;
    uint64_t redist = redist_i->base;
    uint64_t len = redist_i->size;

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
        if (rd >= redist + len) qk_rt_die("no redistributor for this CPU");
        uint64_t typer = *(volatile const uint64_t *)(uintptr_t)(rd + 8);
        if ((typer >> 32) == me) break;
        if ((typer & (1ULL << 4)) != 0) qk_rt_die("no redistributor for this CPU");
        rd += (typer & 2ULL) ? 0x40000ULL : 0x20000ULL;
    }
    write32(rd + 0x14, read32(rd + 0x14) & ~2u);
    while ((read32(rd + 0x14) & 4u) != 0) {}

    uint64_t sgi = rd + 0x10000ULL;
    uint32_t bit = 1u << AARCH64_TIMER_LINE;
#ifdef QK_SPOIL
    write32(sgi + 0x80, read32(sgi + 0x80) & ~bit);
    write32(sgi + 0xc04, read32(sgi + 0xc04) | (2u << ((AARCH64_TIMER_LINE - 16) * 2)));
    *(volatile uint8_t *)(uintptr_t)(sgi + 0x400 + AARCH64_TIMER_LINE) = 0xffu;
    __asm__ volatile("msr cntkctl_el1, %0\nmsr icc_ctlr_el1, %1" ::"r"(0x303ULL), "r"(2ULL));
#endif
    write32(sgi + 0x80, read32(sgi + 0x80) | bit);
    write32(sgi + 0xc04, read32(sgi + 0xc04) & ~(2u << ((AARCH64_TIMER_LINE - 16) * 2)));
    *(volatile uint8_t *)(uintptr_t)(sgi + 0x400 + AARCH64_TIMER_LINE) = 0x80u;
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

uint64_t qk_arch_now_ticks(void) {
    uint64_t t = 0;
    __asm__ volatile("isb\nmrs %0, cntvct_el0" : "=r"(t));
    return t;
}

void qk_arch_arm_timer(uint64_t deadline) {
    __asm__ volatile("msr cntv_cval_el0, %0\nmsr cntv_ctl_el0, %1\nisb" ::"r"(deadline), "r"(1ULL));
}

void qk_arch_stop_timer(void) {
    __asm__ volatile("msr cntv_ctl_el0, xzr\nisb");
}

void qk_arch_idle_hint(void) {
    __asm__ volatile("yield");
}

void qk_arch_ctx_init(QkUserCtx *ctx, uint64_t pc, uint64_t sp) {
    memset(ctx, 0, sizeof(*ctx));
    ctx->words[SP] = sp;
    ctx->words[PC] = pc;
    ctx->words[PSTATE] = 0;
}

void qk_arch_ctx_set_ret1(QkUserCtx *ctx, uint64_t r0) {
    ctx->words[0] = r0;
}

void qk_arch_ctx_set_ret2(QkUserCtx *ctx, uint64_t r0, uint64_t r1) {
    ctx->words[0] = r0;
    ctx->words[1] = r1;
}

void qk_arch_run_user(QkUserCtx *ctx) {
    memcpy(FRAME, ctx->words, sizeof(FRAME));
    run_user();
    memcpy(ctx->words, FRAME, sizeof(FRAME));
}

uint64_t el0_trap(void) {
    uint64_t esr = 0, far = 0;
    __asm__ volatile("mrs %0, esr_el1\nmrs %1, far_el1" : "=r"(esr), "=r"(far));
    switch (qk_arch_classify_trap(esr)) {
    case QK_TRAP_CALL: break;
    case QK_TRAP_INSTRUCTION: qk_rt_on_fault("instruction", far); return 0;
    case QK_TRAP_DATA: qk_rt_on_fault("data", far); return 0;
    case QK_TRAP_PC: qk_rt_on_fault("pc", far); return 0;
    case QK_TRAP_SP: qk_rt_on_fault("sp", far); return 0;
    case QK_TRAP_ILLEGAL: qk_rt_on_fault("illegal", far); return 0;
    case QK_TRAP_OTHER: qk_rt_on_fault("other", esr); return 0;
    }

    uint64_t r0 = FRAME[0], r1 = FRAME[1], r2 = FRAME[2];
    bool resume = qk_rt_on_syscall(FRAME[8], FRAME[0], FRAME[1], FRAME[2], &r0, &r1, &r2);
    FRAME[0] = r0;
    FRAME[1] = r1;
    FRAME[2] = r2;
    return resume ? 1u : 0u;
}

uint64_t el0_irq(void) {
    uint64_t id = 0;
    __asm__ volatile("mrs %0, icc_iar1_el1" : "=r"(id));
    switch (qk_arch_classify_irq(id)) {
    case QK_IRQ_SPURIOUS:
        return 1;
    case QK_IRQ_TIMER:
        __asm__ volatile("msr cntv_ctl_el0, xzr\nisb\nmsr icc_eoir1_el1, %0" ::"r"(id));
        qk_rt_on_timer();
        return 0;
    case QK_IRQ_OTHER:
        qk_rt_die("an interrupt nothing asked for");
    }
    return 0;
}

[[noreturn]] void kernel_trap(uint64_t vector) {
    uint64_t esr = 0, far = 0, elr = 0;
    __asm__ volatile("mrs %0, esr_el1\nmrs %1, far_el1\nmrs %2, elr_el1" : "=r"(esr), "=r"(far), "=r"(elr));
    qk_rt_put("\r\nQK-PANIC trap");
    qk_rt_field("vector", vector);
    qk_rt_field("esr", esr);
    qk_rt_field("far", far);
    qk_rt_field("elr", elr);
    qk_rt_put("\r\n");
    qk_arch_power_off(qk_rt_level(), true);
}
