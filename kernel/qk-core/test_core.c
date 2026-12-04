// SPDX-License-Identifier: BSD-2-Clause
// Unit tests for kernel/qk-core (port of tests/core.rs).
#include "qk_core.h"
#include "../../runtime/bootimage/write.h"
#if !defined(QK_MMU_RISCV64)
#include "../qk-arch-aarch64/aarch64.h"
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fails = 0;
#define CHECK(cond, ...) \
    do { \
        if (!(cond)) { \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
            fprintf(stderr, __VA_ARGS__); \
            fprintf(stderr, "\n"); \
            ++g_fails; \
        } \
    } while (0)

// Sparse fake RAM initialized to DIRTY (0xa5) until explicitly zeroed.
static constexpr uint8_t DIRTY = 0xa5;
static constexpr size_t HT_SIZE = 16384;

typedef struct RamPage {
    uint64_t addr;
    uint8_t data[4096];
    struct RamPage *next;
} RamPage;

typedef struct {
    RamPage *buckets[HT_SIZE];
} Ram;

static size_t ht_hash(uint64_t a) {
    return (size_t)((a >> 12) * 2654435761ULL) & (HT_SIZE - 1);
}

static RamPage *ram_find(const Ram *r, uint64_t addr) {
    uint64_t base = addr & ~(QK_PAGE - 1);
    for (RamPage *p = r->buckets[ht_hash(base)]; p; p = p->next) {
        if (p->addr == base) return p;
    }
    return nullptr;
}

static RamPage *ram_get_or_alloc(Ram *r, uint64_t addr) {
    uint64_t base = addr & ~(QK_PAGE - 1);
    RamPage *p = ram_find(r, base);
    if (p) return p;
    p = malloc(sizeof(RamPage));
    p->addr = base;
    memset(p->data, DIRTY, sizeof(p->data));
    size_t h = ht_hash(base);
    p->next = r->buckets[h];
    r->buckets[h] = p;
    return p;
}

static void ram_free(Ram *r) {
    for (size_t i = 0; i < HT_SIZE; ++i) {
        RamPage *p = r->buckets[i];
        while (p) {
            RamPage *n = p->next;
            free(p);
            p = n;
        }
        r->buckets[i] = nullptr;
    }
}

static uint64_t phys_read(void *ctx, uint64_t t, size_t i) {
    RamPage *p = ram_find((const Ram *)ctx, t);
    if (!p) return 0xa5a5a5a5a5a5a5a5ULL;
    uint64_t v = 0;
    memcpy(&v, p->data + i * 8, 8);
    return v;
}
static void phys_write(void *ctx, uint64_t t, size_t i, uint64_t v) {
    RamPage *p = ram_get_or_alloc((Ram *)ctx, t);
    memcpy(p->data + i * 8, &v, 8);
}
static void phys_zero(void *ctx, uint64_t page) {
    RamPage *p = ram_get_or_alloc((Ram *)ctx, page);
    memset(p->data, 0, sizeof(p->data));
}
static void phys_put(void *ctx, uint64_t at, const uint8_t *b, size_t len) {
    RamPage *p = ram_get_or_alloc((Ram *)ctx, at);
    memcpy(p->data + (size_t)(at % QK_PAGE), b, len);
}
static void phys_get(void *ctx, uint64_t at, uint8_t *out, size_t len) {
    RamPage *p = ram_find((const Ram *)ctx, at);
    if (p) memcpy(out, p->data + (size_t)(at % QK_PAGE), len);
    else memset(out, DIRTY, len);
}

// What was made fit to run, and what it held when it was.
static struct {
    uint64_t page;
    uint8_t held[QK_PAGE];
} g_synced[16];
static size_t g_nsynced;
static void phys_sync_code(void *ctx, uint64_t page) {
    if (g_nsynced >= sizeof(g_synced) / sizeof(g_synced[0])) return;
    g_synced[g_nsynced].page = page;
    phys_get(ctx, page, g_synced[g_nsynced].held, QK_PAGE);
    ++g_nsynced;
}

static QkPhys ram_phys(Ram *r) {
    return (QkPhys){ .ctx = r,
                     .read = phys_read,
                     .write = phys_write,
                     .zero = phys_zero,
                     .put = phys_put,
                     .get = phys_get,
                     .sync_code = phys_sync_code };
}

static void test_frames(void) {
    Ram r = {};
    QkPhys phys = ram_phys(&r);
    QkFrames f = {};
    qk_frames_init(&f);
    qk_frames_add(&f, 0, 3 * QK_PAGE);
    qk_frames_add(&f, 0x10'0800, 2 * QK_PAGE);
    CHECK(qk_frames_left(&f) == 3, "left=3");
    uint64_t p = 0;
    CHECK(qk_frames_take(&f, &phys, &p) && p == QK_PAGE, "p1");
    CHECK(qk_frames_take(&f, &phys, &p) && p == 2 * QK_PAGE, "p2");
    CHECK(qk_frames_take(&f, &phys, &p) && p == 0x10'1000, "p3");
    CHECK(qk_frames_left(&f) == 0 && f.taken == 3, "empty");
    CHECK(!qk_frames_take(&f, &phys, &p), "none");
    // Reclaim and reallocate
    qk_frames_put(&f, &phys, 2 * QK_PAGE);
    qk_frames_put(&f, &phys, QK_PAGE);
    CHECK(qk_frames_left(&f) == 2 && f.taken == 1, "reclaimed 2");
    CHECK(qk_frames_take(&f, &phys, &p) && p == QK_PAGE, "pop LIFO 1");
    CHECK(qk_frames_take(&f, &phys, &p) && p == 2 * QK_PAGE, "pop LIFO 2");
    CHECK(qk_frames_left(&f) == 0 && f.taken == 3, "reused");
    ram_free(&r);
}

static void test_access_bits(void) {
#if defined(QK_MMU_RISCV64)
    struct {
        enum QkAccess a;
        uint64_t r;
        uint64_t w;
        uint64_t x;
        uint64_t u;
    } cases[8] = {
        { QK_ACCESS_KERNEL_RX, 1, 0, 1, 0 },
        { QK_ACCESS_KERNEL_RO, 1, 0, 0, 0 },
        { QK_ACCESS_KERNEL_RW, 1, 1, 0, 0 },
        { QK_ACCESS_DEVICE, 1, 1, 0, 0 },
        { QK_ACCESS_USER_RX, 1, 0, 1, 1 },
        { QK_ACCESS_USER_RO, 1, 0, 0, 1 },
        { QK_ACCESS_USER_RW, 1, 1, 0, 1 },
        { QK_ACCESS_USER_DEVICE, 1, 1, 0, 1 },
    };
    for (size_t i = 0; i < 8; ++i) {
        uint64_t e = qk_mmu_entry(0x8000'1000, cases[i].a);
        CHECK((e & 1u) == 1u, "valid");
        CHECK((((e >> 10) & 0x0fff'ffff'ffffULL) << 12) == 0x8000'1000ULL, "ppn");
        CHECK(((e >> 1) & 1u) == cases[i].r, "r");
        CHECK(((e >> 2) & 1u) == cases[i].w, "w");
        CHECK(((e >> 3) & 1u) == cases[i].x, "x");
        CHECK(((e >> 4) & 1u) == cases[i].u, "u");
        CHECK(((e >> 6) & 1u) == 1u, "a");
        CHECK(((e >> 7) & 1u) == cases[i].w, "d");
    }
#else
    struct {
        enum QkAccess a;
        uint64_t ap;
        uint64_t pxn;
        uint64_t uxn;
    } cases[7] = {
        { QK_ACCESS_KERNEL_RX, 2, 0, 1 },
        { QK_ACCESS_KERNEL_RO, 2, 1, 1 },
        { QK_ACCESS_KERNEL_RW, 0, 1, 1 },
        { QK_ACCESS_DEVICE, 0, 1, 1 },
        { QK_ACCESS_USER_RX, 3, 1, 0 },
        { QK_ACCESS_USER_RO, 3, 1, 1 },
        { QK_ACCESS_USER_RW, 1, 1, 1 },
    };
    for (size_t i = 0; i < 7; ++i) {
        uint64_t e = qk_mmu_entry(0x4000'1000, cases[i].a);
        CHECK((e & 3u) == 3u, "valid page");
        CHECK((e & 0x0000'ffff'ffff'f000ULL) == 0x4000'1000ULL, "addr");
        CHECK(((e >> 6) & 3u) == cases[i].ap, "ap");
        CHECK(((e >> 53) & 1u) == cases[i].pxn, "pxn");
        CHECK(((e >> 54) & 1u) == cases[i].uxn, "uxn");
        CHECK(((e >> 10) & 1u) == 1u, "af");
        CHECK(((e >> 2) & 7u) == (cases[i].a == QK_ACCESS_DEVICE ? 1u : 0u), "attr");
    }
#endif
}

static void test_mmu_and_load(void) {
    Ram r = {};
    QkPhys phys = ram_phys(&r);
    QkFrames f = {};
    qk_frames_init(&f);
    qk_frames_add(&f, 0x4000'0000, 0x1000'0000);
    uint64_t root = 0;
    CHECK(qk_mmu_new_root(&phys, &f, &root) == QK_MMU_OK, "new_root");

    CHECK(qk_mmu_map(root, 0x10'0000, 0x4100'0000, QK_ACCESS_USER_RW, &phys, &f) == QK_MMU_OK, "map");
    uint64_t e = 0;
    CHECK(qk_mmu_walk(root, 0x10'0000, &phys, &e) && e == qk_mmu_entry(0x4100'0000, QK_ACCESS_USER_RW), "walk");
    CHECK(!qk_mmu_walk(root, 0x10'1000, &phys, &e), "unmapped");
    CHECK(!qk_mmu_walk(root, 1ULL << 48, &phys, &e), "high");
    CHECK(qk_mmu_map(root, 0x10'0000, 0x4200'0000, QK_ACCESS_USER_RX, &phys, &f) == QK_MMU_TAKEN, "taken");
    CHECK(qk_mmu_map(root, 0x10'0001, 0x4200'0000, QK_ACCESS_USER_RX, &phys, &f) == QK_MMU_UNALIGNED, "unaligned va");
    CHECK(qk_mmu_map(root, 1ULL << 48, 0x4200'0000, QK_ACCESS_USER_RX, &phys, &f) == QK_MMU_OUT_OF_RANGE, "range va");

    // Clone isolation
    uint64_t kroot = 0;
    CHECK(qk_mmu_new_root(&phys, &f, &kroot) == QK_MMU_OK, "kroot");
    CHECK(qk_mmu_map(kroot, 0x4800'0000, 0x4800'0000, QK_ACCESS_KERNEL_RX, &phys, &f) == QK_MMU_OK, "kmap");
    uint64_t a = 0, b = 0;
    CHECK(qk_mmu_clone_root(kroot, &phys, &f, &a) == QK_MMU_OK, "clone a");
    CHECK(qk_mmu_clone_root(kroot, &phys, &f, &b) == QK_MMU_OK, "clone b");
    CHECK(qk_mmu_map(a, 0x10'0000, 0x5000'0000, QK_ACCESS_USER_RW, &phys, &f) == QK_MMU_OK, "map a");
    CHECK(qk_mmu_walk(a, 0x10'0000, &phys, &e), "a has");
    CHECK(!qk_mmu_walk(b, 0x10'0000, &phys, &e), "b isolated");
    CHECK(!qk_mmu_walk(kroot, 0x10'0000, &phys, &e), "k isolated");

    // copy_from_user
    uint8_t d1[2] = { 1, 2 }, d2[2] = { 3, 4 }, out[4] = {};
    CHECK(qk_mmu_map(a, 0x10'1000, 0x5000'1000, QK_ACCESS_USER_RO, &phys, &f) == QK_MMU_OK, "map a2");
    phys_put(&r, 0x5000'0ffe, d1, 2);
    phys_put(&r, 0x5000'1000, d2, 2);
    CHECK(qk_mmu_copy_from_user(a, 0x10'0ffe, out, 4, &phys) && memcmp(out, "\x01\x02\x03\x04", 4) == 0, "cross-page copy");
    CHECK(!qk_mmu_copy_from_user(a, 0x4800'0000, out, 1, &phys), "kernel rejected");
    CHECK(!qk_mmu_copy_from_user(a, 0, out, 1, &phys), "null rejected");
    CHECK(!qk_mmu_copy_from_user(a, UINT64_MAX - 1, out, 2, &phys), "wrap rejected");

    // Program load
    static constexpr uint64_t FLOOR = 0x0800'0000ULL;
    uint8_t code[5000];
    memset(code, 0xaa, sizeof(code));
    uint8_t data[5000];
    memset(data, 9, sizeof(data));
    uint8_t ro[1] = { 7 };
    BiPart parts[3] = {
        { 0x10'0000, 0x2000, BI_READ | BI_EXEC, code, sizeof(code) },
        { 0x20'0000, 0x3000, BI_READ | BI_WRITE, data, sizeof(data) },
        { 0x30'0000, 0x1000, BI_READ, ro, 1 },
    };
    uint8_t *ibuf = nullptr;
    size_t ilen = 0;
    CHECK(bi_write_image(0x10'0010, 0x4000, parts, 3, &ibuf, &ilen) == BI_OK, "write_image");
    BiImage img = {};
    CHECK(bi_image_parse(ibuf, ilen, &img) == BI_OK, "parse");
    uint64_t uroot = 0;
    CHECK(qk_mmu_new_root(&phys, &f, &uroot) == QK_MMU_OK, "uroot");
    QkStart st = {};
    g_nsynced = 0;
    CHECK(qk_load(&img, uroot, FLOOR, &phys, &f, &st) == QK_LOAD_OK, "load");
    // Every executable page, and no other, after the last write to it.
    CHECK(g_nsynced == 2, "synced %zu pages, not the two of text", g_nsynced);
    for (size_t i = 0; i < 2 && i < g_nsynced; ++i) {
        uint64_t va = 0x10'0000 + i * QK_PAGE, pa = 0;
        CHECK(qk_mmu_user_readable(uroot, va, &phys, &pa) && pa == g_synced[i].page, "synced the page mapped at 0x%llx",
              (unsigned long long)va);
        uint8_t now[QK_PAGE];
        phys_get(&r, g_synced[i].page, now, QK_PAGE);
        CHECK(memcmp(now, g_synced[i].held, QK_PAGE) == 0, "text written after it was synced");
        CHECK(g_synced[i].held[0] == 0xaa, "synced before the text was there");
    }
    CHECK(st.pc == 0x10'0010 && st.sp == FLOOR, "start");
    uint8_t got[5000] = {};
    CHECK(qk_mmu_copy_from_user(uroot, 0x10'0000, got, 5000, &phys) && memcmp(got, code, 5000) == 0, "code bytes");
    CHECK(!qk_mmu_walk(uroot, FLOOR - 0x5000, &phys, &e), "guard page");
    CHECK(qk_mmu_walk(uroot, FLOOR - 0x1000, &phys, &e), "stack top page");
    free(ibuf);

    // Exact frame reclamation on qk_mmu_destroy_user
    uint64_t before_free = qk_frames_left(&f);
    uint64_t clone_u = 0;
    CHECK(qk_mmu_clone_root(kroot, &phys, &f, &clone_u) == QK_MMU_OK, "clone for reclaim");
    CHECK(bi_write_image(0x10'0010, 0x4000, parts, 3, &ibuf, &ilen) == BI_OK, "write_image reclaim");
    CHECK(bi_image_parse(ibuf, ilen, &img) == BI_OK, "parse reclaim");
    CHECK(qk_load(&img, clone_u, FLOOR, &phys, &f, &st) == QK_LOAD_OK, "load reclaim");
    CHECK(qk_frames_left(&f) < before_free, "pages consumed");
    // A device window in the same address space is not the domain's to give back: its
    // page must not come out of the allocator later as somebody's memory.
    constexpr uint64_t WINDOW_PA = 0x0900'0000;
    CHECK(qk_mmu_map(clone_u, 0x10'8000, WINDOW_PA, QK_ACCESS_USER_DEVICE, &phys, &f) == QK_MMU_OK, "map window");
    CHECK(qk_mmu_user_readable(clone_u, 0x10'8000, &phys, nullptr), "a window is the domain's to use");
    qk_mmu_destroy_user(clone_u, FLOOR, &phys, &f);
    CHECK(qk_frames_left(&f) == before_free, "exact 100%% frame reclaim: got %llu want %llu",
          (unsigned long long)qk_frames_left(&f), (unsigned long long)before_free);
    CHECK(qk_mmu_walk(kroot, 0x4800'0000, &phys, &e), "kernel mapping intact after destroy");
    free(ibuf);

    // OverKernel check
    uint8_t z8[8] = {};
    BiPart hi = { FLOOR - 0x2000, 0x1000, BI_READ | BI_EXEC, z8, 8 };
    CHECK(bi_write_image(FLOOR - 0x2000, 0x1000, &hi, 1, &ibuf, &ilen) == BI_OK, "write hi");
    CHECK(bi_image_parse(ibuf, ilen, &img) == BI_OK, "parse hi");
    uint64_t uroot2 = 0;
    CHECK(qk_mmu_new_root(&phys, &f, &uroot2) == QK_MMU_OK, "uroot2");
    CHECK(qk_load(&img, uroot2, FLOOR, &phys, &f, &st) == QK_LOAD_OVER_KERNEL, "guard rejected");
    free(ibuf);

    // A stack bigger than everything under the floor must not wrap round to fit.
    BiPart low = { FLOOR + 0x20'0000, 0x1000, BI_READ | BI_EXEC, z8, 8 };
    CHECK(bi_write_image(FLOOR + 0x20'0000, FLOOR * 2, &low, 1, &ibuf, &ilen) == BI_OK, "write big stack");
    CHECK(bi_image_parse(ibuf, ilen, &img) == BI_OK, "parse big stack");
    uint64_t left = qk_frames_left(&f);
    CHECK(qk_load(&img, uroot2, FLOOR, &phys, &f, &st) == QK_LOAD_OVER_KERNEL, "a stack over the floor is refused");
    CHECK(qk_frames_left(&f) == left, "a refused load keeps no frames");
    free(ibuf);
    ram_free(&r);
}

typedef struct {
    size_t waited[4];
    size_t limit[4];
    bool ended[4];
} Turns;

static size_t turns_alive(const Turns *t) {
    size_t c = 0;
    for (size_t i = 0; i < 4; ++i)
        if (!t->ended[i]) ++c;
    return c;
}

static void walk_turns(bool has_run, size_t me, QkQueue q, Turns t, size_t depth, uint64_t *seen) {
    ++(*seen);
    if (depth == 0) return;
    if (!has_run) {
        size_t id = 0;
        if (!qk_queue_next(&q, &id)) {
            CHECK(turns_alive(&t) == 0, "someone lost");
            return;
        }
        CHECK(!t.ended[id], "ran after end");
        CHECK(t.waited[id] < t.limit[id], "starved");
        for (size_t i = 0; i < 4; ++i) t.waited[i] = (i == id) ? 0 : (t.waited[i] + 1);
        walk_turns(true, id, q, t, depth - 1, seen);
        return;
    }
    size_t held[4];
    size_t nheld = 0;
    size_t x = 0;
    while (qk_queue_next(&q, &x)) held[nheld++] = x;
    for (int stop = 1; stop >= 0; --stop) {
        QkQueue copy = {};
        qk_queue_init(&copy, 4);
        for (size_t i = 0; i < nheld; ++i) CHECK(qk_queue_add(&copy, held[i]), "readd");
        Turns nt = t;
        if (stop) {
            nt.limit[me] = turns_alive(&nt);
            CHECK(qk_queue_add(&copy, me), "requeue");
            CHECK(!qk_queue_add(&copy, me), "no dup");
        } else {
            nt.ended[me] = true;
        }
        walk_turns(false, 0, copy, nt, depth - 1, seen);
    }
}

static void test_sched_and_sys(void) {
    uint64_t seen = 0;
    for (size_t n = 1; n <= 4; ++n) {
        QkQueue q = {};
        qk_queue_init(&q, 4);
        Turns t = {};
        for (size_t i = 0; i < 4; ++i) {
            t.limit[i] = n;
            t.ended[i] = (i >= n);
            if (i < n) CHECK(qk_queue_add(&q, i), "add");
        }
        walk_turns(false, 0, q, t, 64, &seen);
    }
    CHECK(seen > 10'000, "states=%llu", (unsigned long long)seen);

    uint64_t ticks = 0;
    CHECK(qk_sched_slice(62'500'000, &ticks) && ticks == 625'000, "slice");
    CHECK(!qk_sched_slice(99, &ticks), "slow");

    CHECK(qk_sys_decode(QK_SYS_DEBUG, 5, 6, 0).kind == QK_CALL_DEBUG, "debug");
    CHECK(qk_sys_decode(QK_SYS_EXIT, 3, 0, 0).kind == QK_CALL_EXIT, "exit");
    CHECK(qk_sys_decode(QK_SYS_KILL, 2, 0, 0).kind == QK_CALL_KILL, "kill");
    CHECK(qk_sys_decode(QK_SYS_CLOSE, 1, 0, 0).kind == QK_CALL_CLOSE, "close");
    CHECK(qk_sys_decode(1000, 0, 0, 0).kind == QK_CALL_UNKNOWN, "unknown");

    // A slot is 32 bits. Anything above them is refused, not cut off and obeyed.
    static const struct {
        uint64_t call;
        bool a, b, c; // which arguments name a slot
    } SLOTS[] = {
        { QK_SYS_CALL, true, false, true },
        { QK_SYS_TRY_RECV, true, false, false },
        { QK_SYS_REPLY, true, false, true },
        { QK_SYS_SIGNAL_RAISE, true, false, false },
        { QK_SYS_WS_WATCH, true, true, false },
        { QK_SYS_WS_UNWATCH, true, false, false },
        { QK_SYS_WS_WAIT, true, false, false },
    };
    static constexpr uint64_t HIGH = (1ULL << 32) | 1u;
    for (size_t i = 0; i < sizeof(SLOTS) / sizeof(SLOTS[0]); ++i) {
        uint64_t n = SLOTS[i].call;
        enum QkCallKind fits = qk_sys_decode(n, 1, 1, 1).kind;
        CHECK(fits != QK_CALL_UNKNOWN, "call %llu decodes", (unsigned long long)n);
        CHECK(qk_sys_decode(n, UINT32_MAX, UINT32_MAX, UINT32_MAX).kind == fits, "call %llu takes 32 bits",
              (unsigned long long)n);
        CHECK(qk_sys_decode(n, HIGH, 1, 1).kind == (SLOTS[i].a ? QK_CALL_UNKNOWN : fits), "call %llu, first argument",
              (unsigned long long)n);
        CHECK(qk_sys_decode(n, 1, HIGH, 1).kind == (SLOTS[i].b ? QK_CALL_UNKNOWN : fits), "call %llu, second argument",
              (unsigned long long)n);
        CHECK(qk_sys_decode(n, 1, 1, HIGH).kind == (SLOTS[i].c ? QK_CALL_UNKNOWN : fits), "call %llu, third argument",
              (unsigned long long)n);
    }

#if defined(QK_MMU_RISCV64)
    CHECK(qk_arch_classify_trap(8) == QK_TRAP_CALL, "rv64 ecall");
    CHECK(qk_arch_classify_trap(12) == QK_TRAP_INSTRUCTION, "rv64 inst page fault");
    CHECK(qk_arch_classify_trap(1) == QK_TRAP_INSTRUCTION, "rv64 inst access fault");
    CHECK(qk_arch_classify_trap(13) == QK_TRAP_DATA, "rv64 load page fault");
    CHECK(qk_arch_classify_trap(15) == QK_TRAP_DATA, "rv64 store page fault");
    CHECK(qk_arch_classify_trap(5) == QK_TRAP_DATA, "rv64 load access fault");
    CHECK(qk_arch_classify_trap(7) == QK_TRAP_DATA, "rv64 store access fault");
    CHECK(qk_arch_classify_trap(2) == QK_TRAP_ILLEGAL, "rv64 illegal");
    CHECK(qk_arch_classify_trap(0) == QK_TRAP_PC, "rv64 pc misaligned");
    CHECK(qk_arch_classify_trap(3) == QK_TRAP_OTHER, "rv64 breakpoint other");
    CHECK(qk_arch_classify_trap((1ULL << 63) | 5) == QK_TRAP_OTHER, "rv64 irq not sync trap");
    CHECK(qk_arch_classify_irq((1ULL << 63) | 5) == QK_IRQ_TIMER, "rv64 supervisor timer");
    CHECK(qk_arch_classify_irq((1ULL << 63) | 9) == QK_IRQ_OTHER, "rv64 external irq");
    CHECK(qk_arch_classify_irq(5) == QK_IRQ_OTHER, "rv64 sync not irq");
#else
    CHECK(qk_arch_classify_trap(0x15ULL << 26) == QK_TRAP_CALL, "aa64 svc");
    CHECK(qk_arch_classify_trap(0x20ULL << 26) == QK_TRAP_INSTRUCTION, "aa64 inst abort");
    CHECK(qk_arch_classify_trap(0x24ULL << 26) == QK_TRAP_DATA, "aa64 data abort");
    CHECK(qk_arch_classify_trap(0x22ULL << 26) == QK_TRAP_PC, "aa64 pc align");
    CHECK(qk_arch_classify_trap(0x26ULL << 26) == QK_TRAP_SP, "aa64 sp align");
    CHECK(qk_arch_classify_trap(0x00ULL << 26) == QK_TRAP_ILLEGAL, "aa64 unknown");
    CHECK(qk_arch_classify_trap(0x18ULL << 26) == QK_TRAP_ILLEGAL, "aa64 msr trap");
    CHECK(qk_arch_classify_trap(0x01ULL << 26) == QK_TRAP_OTHER, "aa64 wfi other");
    static_assert(AARCH64_TIMER_LINE == 27);
    CHECK(qk_arch_classify_irq(27) == QK_IRQ_TIMER, "aa64 vtimer");
    CHECK(qk_arch_classify_irq(26) == QK_IRQ_OTHER, "aa64 non-timer 26");
    CHECK(qk_arch_classify_irq(30) == QK_IRQ_OTHER, "aa64 non-timer 30");
    CHECK(qk_arch_classify_irq(1020) == QK_IRQ_SPURIOUS, "aa64 spurious 1020");
    CHECK(qk_arch_classify_irq(1023) == QK_IRQ_SPURIOUS, "aa64 spurious 1023");
    CHECK(qk_arch_classify_irq(33) == QK_IRQ_OTHER, "aa64 other irq");
#endif
}

int main(void) {
    test_frames();
    test_access_bits();
    test_mmu_and_load();
    test_sched_and_sys();
    if (g_fails == 0) {
        printf("qk-core: all tests passed\n");
        return 0;
    }
    fprintf(stderr, "qk-core: %d failures\n", g_fails);
    return 1;
}
