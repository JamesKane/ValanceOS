// SPDX-License-Identifier: BSD-2-Clause
// Hostile EL0 probe programs, selected at compile time via -DPROBE_<name>.
// Freestanding C23 for AArch64.
#include <stddef.h>
#include <stdint.h>

[[maybe_unused]] static constexpr uint64_t SYS_EXIT = 0;
[[maybe_unused]] static constexpr uint64_t SYS_DEBUG = 1;
[[maybe_unused]] static constexpr uint64_t SYS_KILL = 2;
[[maybe_unused]] static constexpr uint64_t SYS_CLOSE = 3;
[[maybe_unused]] static constexpr uint64_t SYS_CALL = 4;
[[maybe_unused]] static constexpr uint64_t SYS_TRY_RECV = 5;
[[maybe_unused]] static constexpr uint64_t SYS_REPLY = 6;
[[maybe_unused]] static constexpr uint64_t NO_GIFT = UINT32_MAX;
[[maybe_unused]] static constexpr uint64_t REFUSED = UINT64_MAX;
[[maybe_unused]] static constexpr uint64_t HIGH_SLOT = 1ULL << 32;
// The debug call, with a null pointer and this length, says how many slices have gone.
[[maybe_unused]] static constexpr uint64_t DEBUG_SLICES = UINT64_MAX;
// Where root holds the two children that never end: a child's slot is one more than
// its place in the manifest.
[[maybe_unused]] static constexpr uint64_t SPIN_SLOT = 16;
#if defined(__aarch64__)
[[maybe_unused]] static constexpr uint64_t CALL_SPIN_SLOT = 26;
#elif defined(__riscv)
[[maybe_unused]] static constexpr uint64_t CALL_SPIN_SLOT = 24;
#endif
#if defined(__aarch64__)
[[maybe_unused]] static constexpr uint64_t KERNEL_ADDR = 0x4800'0000ULL;
[[maybe_unused]] static constexpr uint64_t UART_ADDR = 0x0900'0000ULL;
[[maybe_unused]] static constexpr uint64_t GICD_ADDR = 0x0800'0000ULL;
[[maybe_unused]] static constexpr uint64_t GICR_ADDR = 0x080a'0000ULL;
#elif defined(__riscv)
[[maybe_unused]] static constexpr uint64_t KERNEL_ADDR = 0x8800'0000ULL;
[[maybe_unused]] static constexpr uint64_t UART_ADDR = 0x1000'0000ULL;
[[maybe_unused]] static constexpr uint64_t PLIC_ADDR = 0x0c00'0000ULL;
[[maybe_unused]] static constexpr uint64_t CLINT_ADDR = 0x0200'0000ULL;
#endif

#if defined(__aarch64__) && defined(PROBE_dirty_regs)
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
    "mov x8, #0\n"
    "mov x0, #0\n"
    "svc #0\n");
#elif defined(__aarch64__) && defined(PROBE_fresh_regs)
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
    "4: mov x8, #0\nsvc #0\n");
#elif defined(__aarch64__) && defined(PROBE_call_keeps_regs)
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
    "4: mov x8, #0\nsvc #0\n");
#elif defined(__aarch64__) && defined(PROBE_spin)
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
    "1: b 1b\n");
#elif defined(__aarch64__) && defined(PROBE_mask_irq)
__asm__(".global _start\n_start:\nmsr daifset, #0xf\n1: b 1b\n");
#elif defined(__aarch64__) && defined(PROBE_timer_off)
__asm__(".global _start\n_start:\nmsr cntv_ctl_el0, xzr\n1: b 1b\n");
#elif defined(__aarch64__) && defined(PROBE_gic_off)
__asm__(".global _start\n_start:\nmsr icc_igrpen1_el1, xzr\n1: b 1b\n");
#elif defined(__aarch64__) && defined(PROBE_wait_forever)
__asm__(".global _start\n_start:\n1: wfi\nb 1b\n");
#elif defined(__aarch64__) && defined(PROBE_regs_a)
__asm__(
    ".set SEED, 0x100\n"
    ".set FPMODE, 1 << 22\n"
    ".set FPSTATUS, 1 << 27\n"
    ".set FLAGS, 0x9\n"
    ".include \"user/probe/regs.s\"\n");
#elif defined(__aarch64__) && defined(PROBE_regs_b)
__asm__(
    ".set SEED, 0x200\n"
    ".set FPMODE, 2 << 22\n"
    ".set FPSTATUS, 1\n"
    ".set FLAGS, 0x6\n"
    ".include \"user/probe/regs.s\"\n");
#elif defined(__riscv) && defined(PROBE_dirty_regs)
__asm__(
    ".global _start\n"
    "_start:\n"
    ".irp n, 1,3,4,5,6,7,8,9,10,11,12,13,14,15,16,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
    "li x\\n, 0x5a5a\n"
    ".endr\n"
    ".irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
    "fmv.d.x f\\n, x1\n"
    ".endr\n"
    "li x3, 0x21\n"
    "fscsr x3\n"
    "li a7, 0\n"
    "li a0, 0\n"
    "ecall\n");
#elif defined(__riscv) && defined(PROBE_fresh_regs)
__asm__(
    ".global _start\n"
    "_start:\n"
    "or t0, x1, x3\n"
    ".irp n, 4,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
    "or t0, t0, x\\n\n"
    ".endr\n"
    "bnez t0, 1f\n"
    ".irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
    "fmv.x.d t0, f\\n\n"
    "bnez t0, 2f\n"
    ".endr\n"
    "frcsr t0\n"
    "bnez t0, 3f\n"
    "li a0, 0\nj 4f\n"
    "1: li a0, 1\nj 4f\n"
    "2: li a0, 2\nj 4f\n"
    "3: li a0, 3\n"
    "4: li a7, 0\necall\n");
#elif defined(__riscv) && defined(PROBE_call_keeps_regs)
__asm__(
    ".global _start\n"
    "_start:\n"
    "li t0, 0x7a7a\n"
    ".irp n, 1,3,4,6,7,8,9,11,12,13,14,15,16,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
    "li x\\n, \\n\n"
    ".endr\n"
    ".irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
    "fmv.d.x f\\n, t0\n"
    ".endr\n"
    "li a7, 1000\n"
    "ecall\n"
    "li t0, 1000\n"
    "bne a7, t0, 1f\n"
    ".irp n, 1,3,4,6,7,8,9,11,12,13,14,15,16,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
    "li t0, \\n\n"
    "bne x\\n, t0, 1f\n"
    ".endr\n"
    "li t0, 0x7a7a\n"
    ".irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
    "fmv.x.d t1, f\\n\n"
    "bne t1, t0, 2f\n"
    ".endr\n"
    "li a0, 0\nj 4f\n"
    "1: li a0, 1\nj 4f\n"
    "2: li a0, 2\n"
    "4: li a7, 0\necall\n");
#elif defined(__riscv) && defined(PROBE_spin)
__asm__(
    ".global _start\n"
    "_start:\n"
    ".irp n, 1,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
    "li x\\n, 0x5a5a\n"
    ".endr\n"
    ".irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
    "fmv.d.x f\\n, x1\n"
    ".endr\n"
    "1: j 1b\n");
#elif defined(__riscv) && defined(PROBE_mask_irq)
__asm__(".global _start\n_start:\ncsrci sstatus, 2\n1: j 1b\n");
#elif defined(__riscv) && defined(PROBE_timer_off)
__asm__(".global _start\n_start:\ncsrw sie, zero\n1: j 1b\n");
#elif defined(__riscv) && defined(PROBE_regs_a)
__asm__(
    ".set SEED, 0x100\n"
    ".set FCSR_VAL, 0x21\n"
    ".include \"user/probe/regs_rv64.s\"\n");
#elif defined(__riscv) && defined(PROBE_regs_b)
__asm__(
    ".set SEED, 0x200\n"
    ".set FCSR_VAL, 0x42\n"
    ".include \"user/probe/regs_rv64.s\"\n");
#else

#if defined(__aarch64__)
[[maybe_unused]] static inline uint64_t syscall3(uint64_t n, uint64_t a, uint64_t b, uint64_t c, uint64_t *out1) {
    register uint64_t x0 __asm__("x0") = a;
    register uint64_t x1 __asm__("x1") = b;
    register uint64_t x2 __asm__("x2") = c;
    register uint64_t x8 __asm__("x8") = n;
    __asm__ volatile("svc #0" : "+r"(x0), "+r"(x1), "+r"(x2) : "r"(x8) : "memory");
    if (out1) *out1 = x1;
    return x0;
}

[[maybe_unused]] static inline uint64_t syscall2(uint64_t n, uint64_t a, uint64_t b) {
    register uint64_t x0 __asm__("x0") = a;
    register uint64_t x1 __asm__("x1") = b;
    register uint64_t x8 __asm__("x8") = n;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x8) : "memory");
    return x0;
}
#elif defined(__riscv)
[[maybe_unused]] static inline uint64_t syscall3(uint64_t n, uint64_t a, uint64_t b, uint64_t c, uint64_t *out1) {
    register uint64_t a0 __asm__("a0") = a;
    register uint64_t a1 __asm__("a1") = b;
    register uint64_t a2 __asm__("a2") = c;
    register uint64_t a7 __asm__("a7") = n;
    __asm__ volatile("ecall" : "+r"(a0), "+r"(a1), "+r"(a2) : "r"(a7) : "memory");
    if (out1) *out1 = a1;
    return a0;
}

[[maybe_unused]] static inline uint64_t syscall2(uint64_t n, uint64_t a, uint64_t b) {
    register uint64_t a0 __asm__("a0") = a;
    register uint64_t a1 __asm__("a1") = b;
    register uint64_t a7 __asm__("a7") = n;
    __asm__ volatile("ecall" : "+r"(a0) : "r"(a1), "r"(a7) : "memory");
    return a0;
}
#endif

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
#if defined(__aarch64__)
static uint32_t DATA[4] = { 0xd503'201fu, 0xd65f'03c0u, 0, 0 };
#elif defined(__riscv)
static uint32_t DATA[4] = { 0x0000'0013u, 0x0000'8067u, 0, 0 };
#endif
#endif

#if defined(PROBE_stack_overflow)
__attribute__((noinline)) static uint64_t deeper(uint64_t n) {
    if (n == UINT64_MAX) return 0;
    volatile uint64_t pad[64];
    pad[0] = n;
    return deeper(n + 1) + pad[0];
}
#endif

// The image's entry point.
[[noreturn]] void _start(void);

[[noreturn]] void _start(void) {
#if defined(PROBE_last)
    static const char MSG[] = "hello from EL0";
    say(MSG, sizeof(MSG) - 1);
    sys_exit(0);
#elif defined(PROBE_hello)
    static const char MSG[] = "hello from EL0";
    say(MSG, sizeof(MSG) - 1);
    if (syscall2(SYS_DEBUG, 0, DEBUG_SLICES) == REFUSED) {
        // A release kernel has no count to give. Wait a second, then kill by name the
        // two that never end: what else is still running is none of root's business,
        // since how long a second is under load isn't known.
        uint64_t freq = 0, began = 0, now = 0;
#if defined(__aarch64__)
        __asm__ volatile("mrs %0, cntfrq_el0\nmrs %1, cntvct_el0" : "=r"(freq), "=r"(began));
#elif defined(__riscv)
        freq = 10'000'000ULL;
        __asm__ volatile("rdtime %0" : "=r"(began));
#endif
        do {
#if defined(__aarch64__)
            __asm__ volatile("mrs %0, cntvct_el0" : "=r"(now));
#elif defined(__riscv)
            __asm__ volatile("rdtime %0" : "=r"(now));
#endif
        } while (now - began < freq);
        if (syscall2(SYS_KILL, SPIN_SLOT, 0) != 0) sys_exit(21);
        if (syscall2(SYS_KILL, CALL_SPIN_SLOT, 0) != 0) sys_exit(22);
        if (syscall2(SYS_KILL, SPIN_SLOT, 0) != REFUSED) sys_exit(20);
        sys_exit(0);
    }
    // Wait for 25 slices of root's own, by the kernel's count. Round robin gives the
    // others as many, so spin and call_spin have run and regs_a and regs_b, which want
    // 20, are gone.
    while (syscall2(SYS_DEBUG, 0, DEBUG_SLICES) < 25) {}
    // Kill all surviving children (spin & call_spin) via our Child capability slots (2..40).
    uint64_t killed = 0;
    uint64_t first_killed_slot = 0;
    for (uint64_t slot = 2; slot < 40; ++slot) {
        if (syscall2(SYS_KILL, slot, 0) == 0) {
            if (killed == 0) first_killed_slot = slot;
            ++killed;
        }
    }
    // Must have killed spin and call_spin, and a second kill on the same slot must be refused (stale).
    if (killed != 2) sys_exit(10 + killed);
    if (syscall2(SYS_KILL, first_killed_slot, 0) != REFUSED) sys_exit(20);
    sys_exit(0);
#elif defined(PROBE_call_spin)
    while (true) syscall2(1000, 0, 0);
#elif defined(PROBE_ipc_server)
    // Slot 1 is Server<Echo>. Poll try_recv until ipc_client calls, then reply arg + 1.
    uint64_t arg = 0;
    while (syscall3(SYS_TRY_RECV, 1, 0, 0, &arg) == REFUSED) {}
    if (arg != 0x1234) sys_exit(1);
    if (syscall3(SYS_REPLY, HIGH_SLOT | 1, arg + 1, NO_GIFT, nullptr) != REFUSED) sys_exit(3);
    if (syscall3(SYS_REPLY, 1, arg + 1, NO_GIFT, nullptr) != 0) sys_exit(2);
    sys_exit(0);
#elif defined(PROBE_ipc_client)
    // Slot 1 is Client<Echo>. Blocking synchronous call; must receive 0x1235 back.
    // First the same slot with a bit above the 32 it has: no slot at all.
    if (syscall3(SYS_CALL, HIGH_SLOT | 1, 0x1234, NO_GIFT, nullptr) != REFUSED) sys_exit(2);
    uint64_t ret = syscall3(SYS_CALL, 1, 0x1234, NO_GIFT, nullptr);
    if (ret != 0x1235) sys_exit(1);
    sys_exit(0);
#elif defined(PROBE_kill_parent)
    // A child holds no Child capability to its parent (or anything else): every kill must be refused.
    for (uint64_t s = 0; s < 36; ++s) {
        if (syscall2(SYS_KILL, s, 0) != REFUSED) sys_exit(1);
    }
    sys_exit(0);
#elif defined(__aarch64__) && defined(PROBE_touch_gicd)
    *(volatile uint32_t *)(uintptr_t)GICD_ADDR = 0;
    sys_exit(99);
#elif defined(__aarch64__) && defined(PROBE_touch_gicr)
    *(volatile uint32_t *)(uintptr_t)GICR_ADDR = 0;
    sys_exit(99);
#elif defined(__riscv) && defined(PROBE_touch_plic)
    *(volatile uint32_t *)(uintptr_t)PLIC_ADDR = 0;
    sys_exit(99);
#elif defined(__riscv) && defined(PROBE_touch_clint)
    *(volatile uint32_t *)(uintptr_t)CLINT_ADDR = 0;
    sys_exit(99);
#elif defined(PROBE_bad_pointers)
    static const char MINE[] = "mine";
    uint64_t mp = (uint64_t)(uintptr_t)MINE;
    const struct {
        uint64_t at;
        uint64_t len;
    } refused[] = {
        { KERNEL_ADDR, 16 },
        { KERNEL_ADDR + 0x2000, 16 },
        { UART_ADDR, 4 },
#if defined(__aarch64__)
        { GICD_ADDR, 4 },
        { GICR_ADDR, 4 },
#elif defined(__riscv)
        { PLIC_ADDR, 4 },
        { CLINT_ADDR, 4 },
#endif
        { 0, 8 },
        { 0x4000'0000ULL, 8 },
        { UINT64_MAX - 3, 8 },
        { 0x7fff'ffff'0000ULL, 8 },
        { mp, 4096 * 1024 },
        { mp, UINT64_MAX },
    };
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i) {
        if (syscall2(SYS_DEBUG, refused[i].at, refused[i].len) != REFUSED) sys_exit(1);
    }
    if (syscall2(SYS_DEBUG, mp, 4) == REFUSED) sys_exit(2);
    sys_exit(0);
#elif defined(PROBE_unknown_call)
    static constexpr uint64_t CALLS[] = { 100, 101, 255, 1000, UINT64_MAX };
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
#if defined(__aarch64__)
    *(volatile uint32_t *)&DATA[0] = 0xd503'201fu;
#elif defined(__riscv)
    *(volatile uint32_t *)&DATA[0] = 0x0000'0013u;
#endif
    void (*fn)(void) = (void (*)(void))(uintptr_t)DATA;
    fn();
    sys_exit(99);
#elif defined(PROBE_exec_stack)
#if defined(__aarch64__)
    volatile uint32_t code[2] = { 0xd503'201fu, 0xd65f'03c0u };
#elif defined(__riscv)
    volatile uint32_t code[2] = { 0x0000'0013u, 0x0000'8067u };
#endif
    (void)code[0];
    void (*fn)(void) = (void (*)(void))(uintptr_t)code;
    fn();
    sys_exit(99);
#elif defined(PROBE_privileged)
    uint64_t v = 0;
#if defined(__aarch64__)
    __asm__ volatile("mrs %0, sctlr_el1" : "=r"(v));
#elif defined(__riscv)
    __asm__ volatile("csrr %0, sstatus" : "=r"(v));
#endif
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
