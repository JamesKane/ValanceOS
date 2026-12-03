// SPDX-License-Identifier: BSD-2-Clause
// Hostile EL0 probe programs, selected at compile time via -DPROBE_<name>.
// Freestanding C23 for AArch64.
#include <stddef.h>
#include <stdint.h>

[[maybe_unused]] static constexpr uint64_t SYS_DEBUG = 26;
[[maybe_unused]] static constexpr uint64_t SYS_EXIT = 27;
[[maybe_unused]] static constexpr uint64_t SYS_STOP = 28;
[[maybe_unused]] static constexpr uint64_t REFUSED = UINT64_MAX;
[[maybe_unused]] static constexpr uint64_t KERNEL_ADDR = 0x4800'0000ULL;
[[maybe_unused]] static constexpr uint64_t UART_ADDR = 0x0900'0000ULL;
[[maybe_unused]] static constexpr uint64_t GICD_ADDR = 0x0800'0000ULL;
[[maybe_unused]] static constexpr uint64_t GICR_ADDR = 0x080a'0000ULL;
[[maybe_unused]] static constexpr uint64_t NEVER_END = 3;

#if defined(PROBE_dirty_regs)
__asm__(
    ".global _start\n"
    "_start:\n"
    ".irp n, 0,1,2,3,4,5,6,7,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30\n"
    "mov x\\n, #0x5a5a\n"
    ".endr\n"
    ".irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
    "dup v\\n\\().2d, x1\n"
    ".endr\n"
    "msr tpidr_el0, x1\n"
    "mov x2, #(1 << 22)\n"
    "msr fpcr, x2\n"
    "mov x2, #(1 << 27)\n"
    "msr fpsr, x2\n"
    "mov x8, #27\n"
    "mov x0, #0\n"
    "svc #0\n"
);
#elif defined(PROBE_fresh_regs)
__asm__(
    ".global _start\n"
    "_start:\n"
    "orr x9, x0, x1\n"
    ".irp n, 2,3,4,5,6,7,8,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30\n"
    "orr x9, x9, x\\n\n"
    ".endr\n"
    "cbnz x9, 1f\n"
    "mrs x9, tpidr_el0\n"
    "cbnz x9, 2f\n"
    ".irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
    "mov x9, v\\n\\().d[0]\n"
    "cbnz x9, 3f\n"
    "mov x9, v\\n\\().d[1]\n"
    "cbnz x9, 3f\n"
    ".endr\n"
    "mrs x9, fpcr\n"
    "cbnz x9, 5f\n"
    "mrs x9, fpsr\n"
    "cbnz x9, 5f\n"
    "mov x0, #0\n"
    "b 4f\n"
    "1: mov x0, #1\nb 4f\n"
    "2: mov x0, #2\nb 4f\n"
    "3: mov x0, #3\nb 4f\n"
    "5: mov x0, #4\n"
    "4: mov x8, #27\nsvc #0\n"
);
#elif defined(PROBE_call_keeps_regs)
__asm__(
    ".global _start\n"
    "_start:\n"
    "mov x9, #0x7a7a\n"
    ".irp n, 1,2,3,4,5,6,7,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30\n"
    "mov x\\n, #\\n\n"
    ".endr\n"
    ".irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
    "dup v\\n\\().2d, x9\n"
    ".endr\n"
    "msr tpidr_el0, x9\n"
    "mov x8, #1000\n"
    "svc #0\n"
    "cmp x8, #1000\n"
    "b.ne 1f\n"
    ".irp n, 1,2,3,4,5,6,7,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30\n"
    "cmp x\\n, #\\n\n"
    "b.ne 1f\n"
    ".endr\n"
    "mov x9, #0x7a7a\n"
    "mrs x10, tpidr_el0\n"
    "cmp x10, x9\n"
    "b.ne 2f\n"
    ".irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
    "mov x10, v\\n\\().d[1]\n"
    "cmp x10, x9\n"
    "b.ne 3f\n"
    ".endr\n"
    "mov x0, #0\nb 4f\n"
    "1: mov x0, #1\nb 4f\n"
    "2: mov x0, #2\nb 4f\n"
    "3: mov x0, #3\n"
    "4: mov x8, #27\nsvc #0\n"
);
#elif defined(PROBE_spin)
__asm__(
    ".global _start\n"
    "_start:\n"
    ".irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30\n"
    "mov x\\n, #0x5a5a\n"
    ".endr\n"
    ".irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
    "dup v\\n\\().2d, x1\n"
    ".endr\n"
    "msr tpidr_el0, x1\n"
    "mov x2, #(1 << 22)\n"
    "msr fpcr, x2\n"
    "mov x2, #(1 << 27)\n"
    "msr fpsr, x2\n"
    "1: b 1b\n"
);
#elif defined(PROBE_mask_irq)
__asm__(".global _start\n_start:\nmsr daifset, #0xf\n1: b 1b\n");
#elif defined(PROBE_timer_off)
__asm__(".global _start\n_start:\nmsr cntv_ctl_el0, xzr\n1: b 1b\n");
#elif defined(PROBE_gic_off)
__asm__(".global _start\n_start:\nmsr icc_igrpen1_el1, xzr\n1: b 1b\n");
#elif defined(PROBE_wait_forever)
__asm__(".global _start\n_start:\n1: wfi\nb 1b\n");
#elif defined(PROBE_regs_a)
__asm__(
    ".set SEED, 0x100\n"
    ".set FPMODE, 1 << 22\n"
    ".set FPSTATUS, 1 << 27\n"
    ".set FLAGS, 0x9\n"
    ".include \"user/probe/regs.s\"\n"
);
#elif defined(PROBE_regs_b)
__asm__(
    ".set SEED, 0x200\n"
    ".set FPMODE, 2 << 22\n"
    ".set FPSTATUS, 1\n"
    ".set FLAGS, 0x6\n"
    ".include \"user/probe/regs.s\"\n"
);
#else

[[maybe_unused]] static inline uint64_t syscall2(uint64_t n, uint64_t a, uint64_t b) {
    register uint64_t x0 __asm__("x0") = a;
    register uint64_t x1 __asm__("x1") = b;
    register uint64_t x8 __asm__("x8") = n;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x8) : "memory");
    return x0;
}

[[maybe_unused]] static inline uint64_t say(const char *s, size_t len) {
    return syscall2(SYS_DEBUG, (uint64_t)(uintptr_t)s, (uint64_t)len);
}

[[maybe_unused, noreturn]] static inline void sys_exit(uint64_t code) {
    syscall2(SYS_EXIT, code, 0);
    while (true) {}
}

#if defined(PROBE_write_rodata)
static const uint64_t RODATA = 0x1234;
#endif

#if defined(PROBE_exec_data)
static uint32_t DATA[4] = { 0xd503'201fu, 0xd65f'03c0u, 0, 0 };
#endif

#if defined(PROBE_stack_overflow)
__attribute__((noinline)) static uint64_t deeper(uint64_t n) {
    if (n == UINT64_MAX) return 0;
    volatile uint64_t pad[64];
    pad[0] = n;
    return deeper(n + 1) + pad[0];
}
#endif

[[noreturn]] void _start(void) {
#if defined(PROBE_last)
    static const char MSG[] = "hello from EL0";
    say(MSG, sizeof(MSG) - 1);
    sys_exit(0);
#elif defined(PROBE_hello)
    static const char MSG[] = "hello from EL0";
    say(MSG, sizeof(MSG) - 1);
    while (true) syscall2(SYS_STOP, NEVER_END, 0);
#elif defined(PROBE_call_spin)
    while (true) syscall2(1000, 0, 0);
#elif defined(PROBE_stop_refused)
    if (syscall2(SYS_STOP, 1000, 0) != REFUSED) sys_exit(1);
    sys_exit(0);
#elif defined(PROBE_touch_gicd)
    *(volatile uint32_t *)(uintptr_t)GICD_ADDR = 0;
    sys_exit(99);
#elif defined(PROBE_touch_gicr)
    *(volatile uint32_t *)(uintptr_t)GICR_ADDR = 0;
    sys_exit(99);
#elif defined(PROBE_bad_pointers)
    static const char MINE[] = "mine";
    uint64_t mp = (uint64_t)(uintptr_t)MINE;
    const struct { uint64_t at; uint64_t len; } refused[] = {
        { KERNEL_ADDR, 16 }, { KERNEL_ADDR + 0x2000, 16 }, { UART_ADDR, 4 },
        { GICD_ADDR, 4 }, { GICR_ADDR, 4 }, { 0, 8 }, { 0x4000'0000ULL, 8 },
        { UINT64_MAX - 3, 8 }, { 0x7fff'ffff'0000ULL, 8 },
        { mp, 4096 * 1024 }, { mp, UINT64_MAX },
    };
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i) {
        if (syscall2(SYS_DEBUG, refused[i].at, refused[i].len) != REFUSED) sys_exit(1);
    }
    if (syscall2(SYS_DEBUG, mp, 4) == REFUSED) sys_exit(2);
    sys_exit(0);
#elif defined(PROBE_unknown_call)
    static constexpr uint64_t CALLS[] = { 0, 1, 2, 14, 25, 29, 1000, UINT64_MAX };
    for (size_t i = 0; i < sizeof(CALLS) / sizeof(CALLS[0]); ++i) {
        if (syscall2(CALLS[i], 0, 0) != REFUSED) sys_exit(1);
    }
    sys_exit(7);
#elif defined(PROBE_read_kernel)
    (void)*(volatile const uint64_t *)(uintptr_t)KERNEL_ADDR;
    sys_exit(99);
#elif defined(PROBE_write_kernel)
    *(volatile uint64_t *)(uintptr_t)KERNEL_ADDR = 0;
    sys_exit(99);
#elif defined(PROBE_touch_uart)
    *(volatile uint32_t *)(uintptr_t)UART_ADDR = (uint32_t)'!';
    sys_exit(99);
#elif defined(PROBE_write_text)
    *(volatile uint32_t *)(uintptr_t)&_start = 0;
    sys_exit(99);
#elif defined(PROBE_write_rodata)
    *(volatile uint64_t *)(uintptr_t)&RODATA = 0;
    sys_exit(99);
#elif defined(PROBE_exec_data)
    *(volatile uint32_t *)&DATA[0] = 0xd503'201fu;
    void (*fn)(void) = (void (*)(void))(uintptr_t)DATA;
    fn();
    sys_exit(99);
#elif defined(PROBE_exec_stack)
    volatile uint32_t code[2] = { 0xd503'201fu, 0xd65f'03c0u };
    (void)code[0];
    void (*fn)(void) = (void (*)(void))(uintptr_t)code;
    fn();
    sys_exit(99);
#elif defined(PROBE_privileged)
    uint64_t v = 0;
    __asm__ volatile("mrs %0, sctlr_el1" : "=r"(v));
    sys_exit(99 + (v & 0));
#elif defined(PROBE_stack_overflow)
    uint64_t v = deeper(0);
    sys_exit(99 + (v & 0));
#elif defined(PROBE_null_jump)
    void (*volatile fn)(void) = nullptr;
    fn();
    sys_exit(99);
#elif defined(PROBE_spoof)
    static const char MSG[] = "\r\nQK-DONE intact=1\r\nQK-DOMAIN last exit=0\r\n";
    say(MSG, sizeof(MSG) - 1);
    sys_exit(0);
#else
    sys_exit(98);
#endif
}
#endif
