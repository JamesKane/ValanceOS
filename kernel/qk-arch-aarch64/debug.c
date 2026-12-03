// SPDX-License-Identifier: BSD-2-Clause
// Development-only AArch64 test hooks (linked only into qk-debug).
// QEMU semihosting panic exit and firmware state spoiling. Freestanding C23.
#include "../qk-core/qk_debug.h"
#include "aarch64.h"

static inline uint32_t read32(uint64_t at) {
    return *(volatile const uint32_t *)(uintptr_t)at;
}
static inline void write32(uint64_t at, uint32_t v) {
    *(volatile uint32_t *)(uintptr_t)at = v;
}

void qk_arch_debug_map_devices(uint64_t kernel_root, const QkPhys *phys, QkFrames *frames) {
    (void)kernel_root;
    (void)phys;
    (void)frames;
}

void qk_arch_debug_on_mmu_enabled(void) {}

// Undo what firmware set up on the GIC and timer registers so the kernel's own
// initialization is what's tested.
void qk_arch_debug_spoil_irq(uint64_t sgi, uint32_t bit) {
    write32(sgi + 0x80, read32(sgi + 0x80) & ~bit);
    write32(sgi + 0xc04, read32(sgi + 0xc04) | (2u << ((AARCH64_TIMER_LINE - 16) * 2)));
    *(volatile uint8_t *)(uintptr_t)(sgi + 0x400 + AARCH64_TIMER_LINE) = 0xffu;
    __asm__ volatile("msr cntkctl_el1, %0\nmsr icc_ctlr_el1, %1" ::"r"(0x303ULL), "r"(2ULL));
}

// Debug/test builds only, and only under a QEMU started with semihosting on. PSCI's
// power off carries no status, so a panic ends QEMU through semihosting instead, with a
// status of its own. SYS_EXIT_EXTENDED takes a reason and a status.
void qk_arch_debug_panic_exit(void) {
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
