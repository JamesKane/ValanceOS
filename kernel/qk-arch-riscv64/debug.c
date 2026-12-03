// SPDX-License-Identifier: BSD-2-Clause
// Development-only RISC-V 64 test hooks (linked only into qk-rv64-debug).
// QEMU virt sifive_test finisher panic exit and firmware state spoiling. Freestanding C23.
#include "../qk-core/qk_arch.h"
#include "../qk-core/qk_debug.h"
#include "riscv64.h"

// QEMU's virt machine ends with a status of the writer's choosing when its test
// finisher is written. The SBI shutdown didn't give one: measured with QEMU 11.1.3
// and edk2-riscv64 20261117, QEMU exited 0 after SYSTEM_FAILURE. No real chip has
// the device, so it isn't in the machine description. It is mapped just above the
// UART, because mapping it where it lies (below the UART) would pull
// the domains' floor down with it.
static constexpr uint64_t FINISHER_PA = 0x10'0000ULL;
static constexpr uint64_t FINISHER_VA = RISCV64_UART + QK_PAGE;
static constexpr uint32_t FINISHER_FAIL = 0x3333u;
static constexpr uint32_t PANIC_STATUS = 3; // QEMU's own failures exit 1
static uint64_t g_finisher = FINISHER_PA;   // FINISHER_VA once our tables are on

void qk_arch_debug_map_devices(uint64_t kernel_root, const QkPhys *phys, QkFrames *frames) {
    if (qk_mmu_map(kernel_root, FINISHER_VA, FINISHER_PA, QK_ACCESS_DEVICE, phys, frames) != QK_MMU_OK) {
        qk_rt_die("can't map the test finisher");
    }
}

void qk_arch_debug_on_mmu_enabled(void) {
    g_finisher = FINISHER_VA;
}

// Undo what firmware set up on scounteren and sie so the kernel's own initialization
// is what's tested.
void qk_arch_debug_spoil_irq(uint64_t ctx_a, uint32_t ctx_b) {
    (void)ctx_a;
    (void)ctx_b;
    __asm__ volatile("csrw scounteren, %0\ncsrw sie, %1" ::"r"(7ULL), "r"(0x222ULL));
}

void qk_arch_debug_panic_exit(void) {
    *(volatile uint32_t *)(uintptr_t)g_finisher = FINISHER_FAIL | (PANIC_STATUS << 16);
}
