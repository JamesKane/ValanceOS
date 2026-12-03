// SPDX-License-Identifier: BSD-2-Clause
// RISC-V 64 hardware backend implementing kernel/qk-core/qk_arch.h.
// NS16550A UART, OpenSBI TIME/SRST, Sv39 MMU, scause decode, U-mode ctx.
// Freestanding C23.
#include "../../runtime/manifest/manifest.h"
#include "../qk-core/qk_arch.h"
#include "../qk-core/qk_core.h"

extern const Manifest MANIFEST;
extern void rv_run_user(void);
extern void rv_trap_entry(void);
void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);

static constexpr uint64_t UART = 0x1000'0000ULL;
static constexpr uint64_t TIMEBASE_HZ = 10'000'000ULL;
static constexpr uint64_t SATP_SV39 = 8ULL << 60;
static constexpr uint64_t SSTATUS_SPIE = 1ULL << 5;
static constexpr uint64_t SSTATUS_FS_INIT = 1ULL << 13;
static constexpr uint64_t SSTATUS_UXL_MASK = 3ULL << 32;
static constexpr uint64_t SIE_STIE = 1ULL << 5;

#ifdef QK_QEMU_EXIT
// Test builds only. QEMU's virt machine ends with a status of the writer's choosing
// when its test finisher is written. The SBI shutdown didn't give one: measured with
// QEMU 11.1.3 and edk2-riscv64 20261117, QEMU exited 0 after SYSTEM_FAILURE. No real
// chip has the device, so it isn't in the machine description. It is mapped just
// above the UART, because mapping it where it lies (below the UART) would pull the
// domains' floor down with it.
static constexpr uint64_t FINISHER_PA = 0x10'0000ULL;
static constexpr uint64_t FINISHER_VA = UART + QK_PAGE;
static constexpr uint32_t FINISHER_FAIL = 0x3333u;
static constexpr uint32_t PANIC_STATUS = 3; // QEMU's own failures exit 1
static uint64_t g_finisher = FINISHER_PA;   // FINISHER_VA once our tables are on
#endif

static constexpr size_t REG_SP = 2;
static constexpr size_t REG_A0 = 10;
static constexpr size_t REG_A1 = 11;
static constexpr size_t REG_A2 = 12;
static constexpr size_t REG_A7 = 17;
static constexpr size_t REG_SEPC = 32;
static constexpr size_t REG_SSTATUS = 33;
static constexpr size_t FRAME_WORDS = 68;

alignas(16) uint64_t FRAME[FRAME_WORDS];
uint64_t KERNEL_SP;

// Entered from entry.S.
uint64_t rv_user_trap(void);
[[noreturn]] void rv_kernel_trap(void);

// Returns the SBI error code (a0); 0 is success.
static int64_t sbi_call(uint64_t eid, uint64_t fid, uint64_t a0_val, uint64_t a1_val) {
    register uint64_t a0 __asm__("a0") = a0_val;
    register uint64_t a1 __asm__("a1") = a1_val;
    register uint64_t a6 __asm__("a6") = fid;
    register uint64_t a7 __asm__("a7") = eid;
    __asm__ volatile("ecall" : "+r"(a0), "+r"(a1) : "r"(a6), "r"(a7) : "memory");
    return (int64_t)a0;
}

void qk_arch_putc(uint8_t c) {
    while ((*(volatile const uint8_t *)(uintptr_t)(UART + 5) & 0x20u) == 0) {}
    *(volatile uint8_t *)(uintptr_t)UART = c;
}

[[noreturn]] void qk_arch_power_off(uint32_t level, bool panic) {
    (void)level;
    // SBI SRST: reset_type = 0 (SHUTDOWN). On panic, try SYSTEM_FAILURE (1) first.
    // A call that returns was refused. The machine still has to stop, so fall back to
    // NO_REASON (0), but say so first: after that the host sees a clean shutdown, and
    // the serial log is the only record that this was a panic.
    if (panic) {
#ifdef QK_QEMU_EXIT
        *(volatile uint32_t *)(uintptr_t)g_finisher = FINISHER_FAIL | (PANIC_STATUS << 16);
#endif
        int64_t err = sbi_call(0x5352'5354ULL, 0, 0, 1ULL);
        qk_rt_put(err == -2 || err == -3 ? "QK-PANIC-SHUTDOWN: firmware refused the failure reason, shutting down without it\n"
                                         : "QK-PANIC-SHUTDOWN: failure shutdown returned, shutting down without a reason\n");
    }
    (void)sbi_call(0x5352'5354ULL, 0, 0, 0ULL);
    while (true) __asm__ volatile("wfi");
}

uint64_t qk_arch_map_devices(uint64_t kernel_root, const QkPhys *phys, QkFrames *frames) {
    if (qk_mmu_map(kernel_root, UART, UART, QK_ACCESS_DEVICE, phys, frames) != QK_MMU_OK) {
        qk_rt_die("can't build the kernel's map");
    }
#ifdef QK_QEMU_EXIT
    if (qk_mmu_map(kernel_root, FINISHER_VA, FINISHER_PA, QK_ACCESS_DEVICE, phys, frames) != QK_MMU_OK) {
        qk_rt_die("can't map the test finisher");
    }
#endif
    return UART;
}

void qk_arch_enable_mmu(uint64_t root) {
    uint64_t satp = SATP_SV39 | (root >> 12);
    uint64_t stvec = (uint64_t)(uintptr_t)&rv_trap_entry;
    __asm__ volatile(
        "csrw stvec, %0\n"
        "csrw sscratch, zero\n"
        "csrw satp, %1\n"
        "sfence.vma\n"
        "fence.i" ::"r"(stvec),
        "r"(satp) : "memory");
#ifdef QK_QEMU_EXIT
    g_finisher = FINISHER_VA;
#endif
}

void qk_arch_switch_root(uint64_t root) {
    uint64_t satp = SATP_SV39 | (root >> 12);
    __asm__ volatile(
        "fence rw, rw\n"
        "csrw satp, %0\n"
        "sfence.vma" ::"r"(satp) : "memory");
}

void qk_arch_flush_tlb(void) {
    __asm__ volatile("fence rw, rw\nsfence.vma" ::: "memory");
}

uint64_t qk_arch_counter_hz(void) {
    return TIMEBASE_HZ;
}

void qk_arch_init_irq(void) {
#ifdef QK_SPOIL
    __asm__ volatile("csrw scounteren, %0\ncsrw sie, %1" ::"r"(7ULL), "r"(0x222ULL));
#endif
    // Allow U-mode to read `time` (bit 1 = TM) and nothing else.
    __asm__ volatile("csrw scounteren, %0\ncsrw sie, zero" ::"r"(2ULL));
}

uint64_t qk_arch_now_ticks(void) {
    uint64_t t = 0;
    __asm__ volatile("rdtime %0" : "=r"(t));
    return t;
}

void qk_arch_arm_timer(uint64_t deadline) {
    sbi_call(0x5449'4D45ULL, 0, deadline, 0); // SBI TIME: set_timer
    __asm__ volatile("csrs sie, %0" ::"r"(SIE_STIE));
}

void qk_arch_stop_timer(void) {
    __asm__ volatile("csrc sie, %0" ::"r"(SIE_STIE));
    sbi_call(0x5449'4D45ULL, 0, UINT64_MAX, 0);
}

void qk_arch_idle_hint(void) {
    __asm__ volatile("nop");
}

void qk_arch_ctx_init(QkUserCtx *ctx, uint64_t pc, uint64_t sp) {
    memset(ctx, 0, sizeof(*ctx));
    uint64_t live = 0;
    __asm__ volatile("csrr %0, sstatus" : "=r"(live));
    // Preserve only UXL from live sstatus so MXR, UBE, VS, SUM, SPP, SIE never leak into U-mode.
    uint64_t sstatus = (live & SSTATUS_UXL_MASK) | SSTATUS_SPIE | SSTATUS_FS_INIT;
    ctx->words[REG_SP] = sp;
    ctx->words[REG_SEPC] = pc;
    ctx->words[REG_SSTATUS] = sstatus;
}

void qk_arch_ctx_set_ret1(QkUserCtx *ctx, uint64_t r0) {
    ctx->words[REG_A0] = r0;
}

void qk_arch_ctx_set_ret2(QkUserCtx *ctx, uint64_t r0, uint64_t r1) {
    ctx->words[REG_A0] = r0;
    ctx->words[REG_A1] = r1;
}

void qk_arch_run_user(QkUserCtx *ctx) {
    memcpy(FRAME, ctx->words, sizeof(FRAME));
    rv_run_user();
    memcpy(ctx->words, FRAME, sizeof(FRAME));
}

uint64_t rv_user_trap(void) {
    uint64_t scause = 0, stval = 0;
    __asm__ volatile("csrr %0, scause\ncsrr %1, stval" : "=r"(scause), "=r"(stval));

    if ((scause >> 63) != 0) {
        switch (qk_arch_classify_irq(scause)) {
        case QK_IRQ_TIMER:
            qk_arch_stop_timer();
            qk_rt_on_timer();
            return 0;
        case QK_IRQ_SPURIOUS:
            return 1;
        case QK_IRQ_OTHER:
            qk_rt_die("an interrupt nothing asked for");
        }
    }

    switch (qk_arch_classify_trap(scause)) {
    case QK_TRAP_CALL: {
        FRAME[REG_SEPC] += 4;
        uint64_t r0 = FRAME[REG_A0], r1 = FRAME[REG_A1], r2 = FRAME[REG_A2];
        bool resume = qk_rt_on_syscall(FRAME[REG_A7], FRAME[REG_A0], FRAME[REG_A1], FRAME[REG_A2], &r0, &r1, &r2);
        FRAME[REG_A0] = r0;
        FRAME[REG_A1] = r1;
        FRAME[REG_A2] = r2;
        return resume ? 1u : 0u;
    }
    case QK_TRAP_INSTRUCTION: qk_rt_on_fault("instruction", stval); return 0;
    case QK_TRAP_DATA: qk_rt_on_fault("data", stval); return 0;
    case QK_TRAP_PC: qk_rt_on_fault("pc", stval); return 0;
    case QK_TRAP_SP: qk_rt_on_fault("sp", stval); return 0;
    case QK_TRAP_ILLEGAL: qk_rt_on_fault("illegal", stval); return 0;
    case QK_TRAP_OTHER: qk_rt_on_fault("other", scause); return 0;
    }
    return 0;
}

[[noreturn]] void rv_kernel_trap(void) {
    uint64_t scause = 0, stval = 0, sepc = 0;
    __asm__ volatile("csrr %0, scause\ncsrr %1, stval\ncsrr %2, sepc" : "=r"(scause), "=r"(stval), "=r"(sepc));
    qk_rt_put("\r\nQK-PANIC trap");
    qk_rt_field("scause", scause);
    qk_rt_field("stval", stval);
    qk_rt_field("sepc", sepc);
    qk_rt_put("\r\n");
    qk_arch_power_off(qk_rt_level(), true);
}
