// SPDX-License-Identifier: BSD-2-Clause
// Not the kernel: what proves the handoff, standing where it will stand.
// Freestanding C23 for AArch64.
#include "../../runtime/bootimage/bootimage.h"
#include "../../runtime/handoff/handoff.h"

#if defined(__aarch64__)
static constexpr uintptr_t UART_ADDR = 0x0900'0000ULL;

__asm__(
    ".global _start\n"
    "_start:\n"
    "    ldr x1, [x0, #96]\n"
    "    mov sp, x1\n"
    "    bl kmain\n"
    "1:  wfe\n"
    "    b 1b\n");
#elif defined(__riscv)
static constexpr uintptr_t UART_ADDR = 0x1000'0000ULL;

__asm__(
    ".global _start\n"
    "_start:\n"
    "    ld sp, 96(a0)\n"
    "    call kmain\n"
    "1:  wfi\n"
    "    j 1b\n");
#else
#error "unsupported architecture"
#endif

// Compiler-generated freestanding helpers.
// The compiler emits calls to these, and nothing else declares them.
void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
void *memmove(void *dst, const void *src, size_t n);
// Entered from the assembly above.
[[noreturn]] void kmain(const uint8_t *at);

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

static inline void uart_putc(uint8_t c) {
#if defined(__aarch64__)
    *(volatile uint32_t *)UART_ADDR = (uint32_t)c;
#elif defined(__riscv)
    while ((*(volatile const uint8_t *)(UART_ADDR + 5) & 0x20u) == 0) {}
    *(volatile uint8_t *)UART_ADDR = c;
#endif
}

static void put(const char *s) {
    while (*s) uart_putc((uint8_t)*s++);
}

static void hex(uint64_t v) {
    static const char HEX[] = "0123456789abcdef";
    put("0x");
    bool started = false;
    for (int i = 15; i >= 0; --i) {
        uint64_t d = (v >> (i * 4)) & 0xfu;
        if (d != 0 || started || i == 0) {
            started = true;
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

[[noreturn]] static void power_off(uint64_t level) {
#if defined(__aarch64__)
    register uint64_t x0 __asm__("x0") = 0x8400'0008ULL;
    if (level == 2) {
        __asm__ volatile("smc #0" ::"r"(x0));
    } else {
        __asm__ volatile("hvc #0" ::"r"(x0));
    }
    while (true) __asm__ volatile("wfe");
#elif defined(__riscv)
    (void)level;
    register uint64_t a0 __asm__("a0") = 0; // SHUTDOWN
    register uint64_t a1 __asm__("a1") = 0; // NO_REASON
    register uint64_t a6 __asm__("a6") = 0; // FID 0
    register uint64_t a7 __asm__("a7") = 0x5352'5354ULL; // SBI SRST
    __asm__ volatile("ecall" : "+r"(a0), "+r"(a1) : "r"(a6), "r"(a7) : "memory");
    while (true) __asm__ volatile("wfi");
#endif
}

[[noreturn]] static void fail(const char *why, uint64_t level) {
    put("\r\nVALANCE-FAIL ");
    put(why);
    put("\r\n");
    power_off(level);
}

static volatile uint64_t DATA = 0x1234'5678'9abc'def0ULL;
static volatile uint64_t ZEROS[8192];

[[noreturn]] void kmain(const uint8_t *at) {
    put("\r\nVALANCE-KERNEL");
#if defined(__aarch64__)
    uint64_t el = 0, sctlr = 0, daif = 0;
    __asm__ volatile("mrs %0, CurrentEL" : "=r"(el));
    uint64_t level = (el >> 2) & 3u;
    if (level == 2) __asm__ volatile("mrs %0, sctlr_el2" : "=r"(sctlr));
    else __asm__ volatile("mrs %0, sctlr_el1" : "=r"(sctlr));
    __asm__ volatile("mrs %0, daif" : "=r"(daif));

    if ((sctlr & 1u) != 0) fail("the MMU is on", level);
    if ((sctlr & 4u) != 0) fail("the data cache is on", level);
    if ((daif & 0x3c0u) != 0x3c0u) fail("interrupts aren't masked", level);
#elif defined(__riscv)
    uint64_t level = 1;
    uint64_t satp = 0, sstatus = 0, sie = 0;
    __asm__ volatile("csrr %0, satp\ncsrr %1, sstatus\ncsrr %2, sie" : "=r"(satp), "=r"(sstatus), "=r"(sie));
    if (satp != 0) fail("the MMU is on", level);
    if ((sstatus & 2u) != 0 || sie != 0) fail("interrupts aren't masked", level);
#endif
    if (DATA != 0x1234'5678'9abc'def0ULL) fail("initial data is wrong", level);
    for (size_t i = 0; i < 8192; ++i) {
        if (ZEROS[i] != 0) fail("bss isn't zero", level);
    }

    size_t n = 0;
    if (ho_length_of(at, 16, &n) != HO_OK) fail("no handoff", level);
    HoHandoff h = {};
    if (ho_parse(at, n, &h) != HO_OK) fail("the handoff doesn't parse", level);
    if ((uint64_t)h.level != level) fail("the handoff has the wrong EL", level);

    uint64_t sp = 0;
#if defined(__aarch64__)
    __asm__ volatile("mov %0, sp" : "=r"(sp));
#elif defined(__riscv)
    __asm__ volatile("mv %0, sp" : "=r"(sp));
#endif
    bool stack_ok = false, kern_ok = false;
    uint64_t me = (uint64_t)(uintptr_t)&kmain;
    for (size_t i = 0; i < h.count; ++i) {
        HoRegion r = ho_region_at(&h, i);
        if (r.kind == HO_KIND_STACK && sp >= r.base && sp < ho_region_end(r)) stack_ok = true;
        if (r.kind == HO_KIND_KERNEL && me >= r.base && me < ho_region_end(r)) kern_ok = true;
    }
    if (!stack_ok) fail("not on the promised stack", level);
    if (!kern_ok) fail("not in a Kernel region", level);

    const uint8_t *image = (const uint8_t *)(uintptr_t)h.bundle;
    BiBundle b = {};
    if (bi_bundle_parse(image, (size_t)h.bundle_len, &b) != BI_OK) fail("the bundle didn't survive", level);
#if defined(__aarch64__)
    if (bi_bundle_for_chip_cstr(&b, "virt") != BI_OK) fail("the wrong chip", level);
#elif defined(__riscv)
    if (bi_bundle_for_chip_cstr(&b, "virt_rv64") != BI_OK) fail("the wrong chip", level);
#else
#error "unsupported architecture"
#endif
    if (!bi_bundle_find_cstr(&b, "kernel", nullptr)) fail("no kernel in the bundle", level);

    uint64_t free_bytes = 0, regions = 0, runtime = 0;
    for (size_t i = 0; i < h.count; ++i) {
        HoRegion r = ho_region_at(&h, i);
        ++regions;
        if (r.kind == HO_KIND_RUNTIME) runtime += r.len;
        if (r.kind != HO_KIND_FREE) continue;
        free_bytes += r.len;
        uint64_t ps[2] = { r.base, ho_region_end(r) - 4096 };
        for (size_t k = 0; k < 2; ++k) {
            volatile uint64_t *ptr = (volatile uint64_t *)(uintptr_t)ps[k];
            *ptr = 0xfeed'face'cafe'beefULL;
            if (*ptr != 0xfeed'face'cafe'beefULL) fail("free memory won't hold a value", level);
        }
    }
    if (bi_bundle_parse(image, (size_t)h.bundle_len, nullptr) != BI_OK) fail("free memory overlapped the bundle", level);
    if (ho_parse(at, n, nullptr) != HO_OK) fail("free memory overlapped the handoff", level);

    uint64_t e2h = 0;
#if defined(__aarch64__)
    if (level == 2) {
        uint64_t hcr = 0;
        __asm__ volatile("mrs %0, hcr_el2" : "=r"(hcr));
        e2h = (hcr >> 34) & 1u;
    }
#endif

    field("el", level);
    field("e2h", e2h);
    field("runtime", runtime);
    field("entropy", (uint64_t)h.entropy);
    field("strong", ho_strong(&h) ? 1u : 0u);
    field("regions", regions);
    field("free", free_bytes);
    field("rsdp", h.rsdp);
    field("dtb", h.dtb);
    put(" seed=");
    static const char HEX[] = "0123456789abcdef";
    for (size_t i = 0; i < 32; ++i) {
        uart_putc((uint8_t)HEX[h.seed[i] >> 4]);
        uart_putc((uint8_t)HEX[h.seed[i] & 0xfu]);
    }
    put("\r\nVALANCE-OK\r\n");
    power_off(level);
}
