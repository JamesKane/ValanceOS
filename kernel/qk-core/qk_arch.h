// SPDX-License-Identifier: BSD-2-Clause
// The architecture seam: implemented once by each kernel/qk-arch-* backend.
// Freestanding C23.
#pragma once

#include "qk_core.h"
#include <stddef.h>
#include <stdint.h>

// Enough room for any supported ISA's full U-mode/EL0 state:
// - AArch64: 102 u64 words (x0..x30, sp, pc, pstate, q0..q31, fpcr, fpsr, tpidr_el0)
// - RISC-V 64: 68 u64 words (x0..x31, sepc, sstatus, f0..f31, fcsr, pad)
static constexpr size_t QK_ARCH_CTX_WORDS = 104;

typedef struct {
    alignas(16) uint64_t words[QK_ARCH_CTX_WORDS];
} QkUserCtx;

// ---- Implemented by kernel/qk-arch-<isa>/ ----------------------------------

void qk_arch_putc(uint8_t c);
[[noreturn]] void qk_arch_power_off(uint32_t level, bool panic);

// Map arch-specific MMIO devices (UART, interrupt controller, etc.) into
// kernel_root, and return the lowest device address for the user/kernel floor.
uint64_t qk_arch_map_devices(uint64_t kernel_root, const QkPhys *phys, QkFrames *frames);

void qk_arch_enable_mmu(uint64_t root);
void qk_arch_switch_root(uint64_t root);
void qk_arch_flush_tlb(void);
// Makes a page the kernel has just written, at this address, fit for a program to run
// from at whatever address it is mapped: data written out, stale instructions gone.
void qk_arch_sync_code(uint64_t page);

uint64_t qk_arch_counter_hz(void);
void qk_arch_init_irq(void);

uint64_t qk_arch_now_ticks(void);
void qk_arch_arm_timer(uint64_t deadline);
void qk_arch_stop_timer(void);
void qk_arch_idle_hint(void);

void qk_arch_ctx_init(QkUserCtx *ctx, uint64_t pc, uint64_t sp);
// Write only the first return register (x0/a0), preserving r1 (x1/a1) so blocking
// single-value syscalls (such as ws_wait wake/timeout) match immediate-return ABI.
void qk_arch_ctx_set_ret1(QkUserCtx *ctx, uint64_t r0);
// Write both return registers (x0/x1 or a0/a1) for two-value returns (IPC call).
void qk_arch_ctx_set_ret2(QkUserCtx *ctx, uint64_t r0, uint64_t r1);
void qk_arch_run_user(QkUserCtx *ctx);

// ---- Callbacks implemented by kernel/qk-core/runtime.c ---------------------

[[noreturn]] void qk_rt_kmain(const uint8_t *handoff_at);
[[noreturn]] void qk_rt_die(const char *why);
uint32_t qk_rt_level(void);
void qk_rt_put(const char *s);
void qk_rt_field(const char *name, uint64_t v);

// Returns true to resume user immediately, false to leave qk_arch_run_user().
bool qk_rt_on_syscall(uint64_t num, uint64_t a, uint64_t b, uint64_t c,
                      uint64_t *r0, uint64_t *r1, uint64_t *r2);
void qk_rt_on_fault(const char *why, uint64_t addr);
void qk_rt_on_timer(void);
