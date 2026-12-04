// SPDX-License-Identifier: BSD-2-Clause
// Development-only debug and test hooks. Compiled into qk-debug / qk-rv64-debug
// when QK_DEBUG is defined; zero-cost inline stubs in release builds.
#pragma once

#include "qk_core.h"
#include <stddef.h>
#include <stdint.h>

// With a null pointer, this length asks the debug call how many times the caller has
// run and come back off the CPU. A guest can't tell from its own clock: a busy host
// stops QEMU's CPU, which looks the same as being stopped.
static constexpr uint64_t QK_DEBUG_SLICES = UINT64_MAX;

#ifdef QK_DEBUG

uint64_t qk_debug_sys_write(uint64_t root, const char *dom_name, uint64_t slices, uint64_t ptr, uint64_t len,
                            const QkPhys *phys);
void qk_debug_check_bundle_intact(const uint8_t *image, size_t len);

void qk_arch_debug_map_devices(uint64_t kernel_root, const QkPhys *phys, QkFrames *frames);
void qk_arch_debug_on_mmu_enabled(void);
void qk_arch_debug_spoil_irq(uint64_t ctx_a, uint32_t ctx_b);
void qk_arch_debug_panic_exit(void);

#else

static inline uint64_t qk_debug_sys_write(uint64_t root, const char *dom_name, uint64_t slices, uint64_t ptr,
                                          uint64_t len, const QkPhys *phys) {
    (void)slices;
    (void)root;
    (void)dom_name;
    (void)ptr;
    (void)len;
    (void)phys;
    return QK_REFUSED;
}

static inline void qk_debug_check_bundle_intact(const uint8_t *image, size_t len) {
    (void)image;
    (void)len;
}

static inline void qk_arch_debug_map_devices(uint64_t kernel_root, const QkPhys *phys, QkFrames *frames) {
    (void)kernel_root;
    (void)phys;
    (void)frames;
}

static inline void qk_arch_debug_on_mmu_enabled(void) {}

static inline void qk_arch_debug_spoil_irq(uint64_t ctx_a, uint32_t ctx_b) {
    (void)ctx_a;
    (void)ctx_b;
}

static inline void qk_arch_debug_panic_exit(void) {}

#endif
