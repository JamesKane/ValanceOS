// SPDX-License-Identifier: BSD-2-Clause
// Unit tests for runtime/handoff (port of tests/format.rs).
#include "handoff.h"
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

static constexpr uint64_t P = HO_PAGE;

static void set32(uint8_t *b, size_t at, uint32_t v) {
    b[at] = (uint8_t)v;
    b[at + 1] = (uint8_t)(v >> 8);
    b[at + 2] = (uint8_t)(v >> 16);
    b[at + 3] = (uint8_t)(v >> 24);
}
static void set64(uint8_t *b, size_t at, uint64_t v) {
    set32(b, at, (uint32_t)v);
    set32(b, at + 4, (uint32_t)(v >> 32));
}
static uint64_t get64(const uint8_t *b, size_t at) {
    uint64_t v = 0;
    for (size_t i = 0; i < 8; ++i) v |= (uint64_t)b[at + i] << (i * 8);
    return v;
}

static void make_map(HoRegions *m) {
    ho_regions_init(m);
    CHECK(ho_regions_claim(m, 0x4000'0000, 0x1000'0000, HO_KIND_FREE) == HO_OK, "claim free");
    CHECK(ho_regions_claim(m, 0x4800'0000, 4 * P, HO_KIND_KERNEL) == HO_OK, "claim kernel");
    CHECK(ho_regions_claim(m, 0x4900'0000, 8 * P, HO_KIND_BUNDLE) == HO_OK, "claim bundle");
    CHECK(ho_regions_claim(m, 0x4a00'0000, P, HO_KIND_HANDOFF) == HO_OK, "claim handoff");
    CHECK(ho_regions_claim(m, 0x4b00'0000, 16 * P, HO_KIND_STACK) == HO_OK, "claim stack");
    CHECK(ho_regions_claim(m, 0x4c00'0000, 2 * P, HO_KIND_TABLES) == HO_OK, "claim tables");
}

static HoFacts make_facts(void) {
    HoFacts f = {
        .entropy = HO_FROM_FIRMWARE,
        .level = 2,
        .at = 0x4a00'0000,
        .rsdp = 0x4c00'0018,
        .dtb = 0,
        .bundle = 0x4900'0000,
        .bundle_len = 8 * P - 100,
        .stack_top = 0x4b00'0000 + 16 * P,
    };
    memset(f.seed, 7, 32);
    return f;
}

static size_t make_good(uint8_t buf[16384]) {
    HoRegions m = {};
    make_map(&m);
    HoFacts f = make_facts();
    size_t n = 0;
    CHECK(ho_write(buf, 16384, &f, &m, &n) == HO_OK, "make_good");
    return n;
}

static size_t row_of(enum HoKind k) {
    uint8_t buf[16384];
    size_t n = make_good(buf);
    HoHandoff h = {};
    CHECK(ho_parse(buf, n, &h) == HO_OK, "parse");
    for (size_t i = 0; i < h.count; ++i) {
        if (ho_region_at(&h, i).kind == k) return HO_HEADER + i * HO_REGION_BYTES;
    }
    CHECK(false, "kind not found");
    return 0;
}

#define CHECK_BROKEN(mut, want) \
    do { \
        uint8_t _b[16384]; \
        size_t _n = make_good(_b); \
        { mut; } \
        enum HoBad _e = ho_parse(_b, _n, nullptr); \
        CHECK(_e == (want), "expected %u got %u", (unsigned)(want), (unsigned)_e); \
    } while (0)

#define CHECK_WITH(mut, want) \
    do { \
        HoRegions _m = {}; \
        make_map(&_m); \
        HoFacts _f = make_facts(); \
        { mut; } \
        uint8_t _b[16384]; \
        size_t _n = 0; \
        enum HoBad _e = ho_write(_b, sizeof(_b), &_f, &_m, &_n); \
        CHECK(_e == (want), "with expected %u got %u", (unsigned)(want), (unsigned)_e); \
    } while (0)

static void test_good(void) {
    uint8_t buf[16384];
    size_t n = make_good(buf);
    size_t len = 0;
    CHECK(ho_length_of(buf, n, &len) == HO_OK && len == n, "length_of");
    HoHandoff h = {};
    CHECK(ho_parse(buf, n, &h) == HO_OK, "parse");
    uint8_t sevens[32];
    memset(sevens, 7, 32);
    CHECK(memcmp(h.seed, sevens, 32) == 0 && h.level == 2 && h.rsdp == 0x4c00'0018 && h.dtb == 0, "fields");
    CHECK(ho_strong(&h), "strong");
    uint64_t total = 0, end = 0;
    for (size_t i = 0; i < h.count; ++i) {
        HoRegion r = ho_region_at(&h, i);
        total += r.len;
        CHECK(r.base >= end, "ordered");
        end = ho_region_end(r);
    }
    CHECK(total == 0x1000'0000, "total");
    CHECK(ho_free_bytes(&h) == 0x1000'0000 - 31 * P, "free_bytes");
}

static void test_counter_seed(void) {
    HoRegions m = {};
    make_map(&m);
    HoFacts f = make_facts();
    uint8_t buf[16384];
    size_t n = 0;
    HoHandoff h = {};
    f.entropy = HO_FROM_COUNTER;
    CHECK(ho_write(buf, sizeof(buf), &f, &m, &n) == HO_OK, "write counter");
    CHECK(ho_parse(buf, n, &h) == HO_OK && !ho_strong(&h), "counter not strong");
    f.entropy = HO_FROM_COUNTER | HO_FROM_CPU;
    CHECK(ho_write(buf, sizeof(buf), &f, &m, &n) == HO_OK, "write counter+cpu");
    CHECK(ho_parse(buf, n, &h) == HO_OK && ho_strong(&h), "cpu is strong");
}

static void test_rules(void) {
    uint8_t z16[16] = {};
    CHECK(ho_parse(z16, 0, nullptr) == HO_BAD_SHORT, "empty");
    CHECK(ho_length_of(z16, 8, nullptr) == HO_BAD_SHORT, "short len");
    CHECK(ho_length_of(z16, 16, nullptr) == HO_BAD_MAGIC, "bad magic len");
    uint8_t b[16384];
    size_t n = make_good(b);
    set64(b, 8, UINT64_MAX);
    CHECK(ho_length_of(b, n, nullptr) == HO_BAD_LENGTH, "huge len");

    CHECK_BROKEN(_b[1] = 0, HO_BAD_MAGIC);
    CHECK_BROKEN(set32(_b, 4, 2), HO_BAD_VERSION);
    CHECK_BROKEN(set64(_b, 8, 1), HO_BAD_LENGTH);
    CHECK_BROKEN(_b[127] = 1, HO_BAD_RESERVED);
    CHECK_BROKEN(set32(_b, 104, 513), HO_BAD_TOO_MANY);
    CHECK_BROKEN(set32(_b, 104, 1), HO_BAD_LENGTH);
    CHECK_WITH(_f.level = 0, HO_BAD_LEVEL);
    CHECK_WITH(_f.level = 3, HO_BAD_LEVEL);
    CHECK_WITH(memset(_f.seed, 0, 32), HO_BAD_SEED);
    CHECK_WITH(_f.entropy = 0, HO_BAD_SEED);
    CHECK_WITH(_f.entropy = 8, HO_BAD_SEED);

    size_t k = row_of(HO_KIND_KERNEL);
    CHECK_BROKEN(_b[k + 23] = 1, HO_BAD_RESERVED);
    CHECK_BROKEN(set64(_b, k + 8, 0), HO_BAD_EMPTY);
    CHECK_BROKEN(set64(_b, k, 0x4800'0001), HO_BAD_UNALIGNED);
    CHECK_BROKEN(set64(_b, k + 8, 100), HO_BAD_UNALIGNED);
    CHECK_BROKEN(set64(_b, k + 8, UINT64_MAX - 4095), HO_BAD_OUT_OF_RANGE);
    CHECK_BROKEN(set32(_b, k + 16, 99), HO_BAD_UNKNOWN_KIND);
    CHECK_BROKEN(set32(_b, k + 16, 0), HO_BAD_UNKNOWN_KIND);
    CHECK_BROKEN(set64(_b, k, 0x4000'0000), HO_BAD_OVERLAP);
    CHECK_BROKEN(set32(_b, k + 16, HO_KIND_FREE), HO_BAD_NOT_MERGED);
    CHECK_BROKEN(set32(_b, row_of(HO_KIND_STACK) + 16, HO_KIND_RESERVED), HO_BAD_COUNT);
    CHECK_BROKEN(set32(_b, row_of(HO_KIND_BUNDLE) + 16, HO_KIND_RESERVED), HO_BAD_COUNT);
    CHECK_BROKEN(set32(_b, row_of(HO_KIND_HANDOFF) + 16, HO_KIND_RESERVED), HO_BAD_COUNT);
    CHECK_BROKEN(set32(_b, k + 16, HO_KIND_RESERVED), HO_BAD_COUNT);
    CHECK_WITH(_f.at = 0x4000'0000, HO_BAD_MISPLACED);
    CHECK_WITH(_f.at = 0x4a00'0000 + P - 8, HO_BAD_MISPLACED);
    CHECK_WITH(_f.bundle = 0x4000'0000, HO_BAD_MISPLACED);
    CHECK_WITH(_f.bundle_len = 0, HO_BAD_MISPLACED);
    CHECK_WITH(_f.bundle_len = 9 * P, HO_BAD_MISPLACED);
    CHECK_WITH(_f.bundle_len = UINT64_MAX, HO_BAD_OUT_OF_RANGE);
    CHECK_WITH(_f.stack_top = 0, HO_BAD_MISPLACED);
    CHECK_WITH(_f.stack_top = 0x4000'1000, HO_BAD_MISPLACED);
    CHECK_WITH(_f.stack_top -= P, HO_BAD_MISPLACED);
    CHECK_WITH(_f.rsdp = 0x4000'0000, HO_BAD_MISPLACED);
    CHECK_WITH(_f.dtb = 0x4000'0000, HO_BAD_MISPLACED);
}

static void test_claims(void) {
    HoRegions m = {};
    ho_regions_init(&m);
    CHECK(ho_regions_claim(&m, 0, 10 * P, HO_KIND_FREE) == HO_OK, "c1");
    CHECK(ho_regions_claim(&m, 2 * P, 2 * P, HO_KIND_RESERVED) == HO_OK, "c2");
    CHECK(m.n == 3 && m.list[0].len == 2 * P && m.list[1].kind == HO_KIND_RESERVED && m.list[2].base == 4 * P, "hole");
    CHECK(ho_regions_claim(&m, 2 * P, 2 * P, HO_KIND_FREE) == HO_OK, "merge");
    CHECK(m.n == 1 && m.list[0].len == 10 * P, "merged");
    CHECK(ho_regions_claim(&m, 20 * P, P, HO_KIND_RUNTIME) == HO_OK, "rt");
    CHECK(ho_regions_claim(&m, 5 * P, 20 * P, HO_KIND_KERNEL) == HO_OK, "swallow");
    CHECK(m.n == 2 && m.list[0].len == 5 * P && m.list[1].len == 20 * P && m.list[1].kind == HO_KIND_KERNEL, "swallowed");
    CHECK(ho_regions_claim(&m, 1, P, HO_KIND_FREE) == HO_BAD_UNALIGNED, "unaligned");
    CHECK(ho_regions_claim(&m, 0, 0, HO_KIND_FREE) == HO_BAD_EMPTY, "empty");
    CHECK(ho_regions_claim(&m, UINT64_MAX - 4095, 2 * P, HO_KIND_FREE) == HO_BAD_OUT_OF_RANGE, "wrap");

    ho_regions_init(&m);
    for (uint64_t i = 0; i < HO_MAX_REGIONS; ++i) {
        CHECK(ho_regions_claim(&m, i * 2 * P, P, HO_KIND_FREE) == HO_OK, "fill %llu", (unsigned long long)i);
    }
    CHECK(ho_regions_claim(&m, 1ULL << 40, P, HO_KIND_FREE) == HO_BAD_TOO_MANY, "full");
    CHECK(m.n == HO_MAX_REGIONS, "count max");
}

static void test_page_model(void) {
    static constexpr size_t PAGES = 256;
    static constexpr enum HoKind KINDS[5] = { HO_KIND_FREE, HO_KIND_KERNEL, HO_KIND_RESERVED, HO_KIND_TABLES, HO_KIND_RUNTIME };
    uint64_t x = 0x9e37'79b9'7f4a'7c15ULL;
    HoRegions m = {};
    for (int iter = 0; iter < 3000; ++iter) {
        ho_regions_init(&m);
        uint32_t model[PAGES] = {};
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        uint64_t steps = 1 + (x % 40);
        for (uint64_t s = 0; s < steps; ++s) {
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            uint64_t a = x % PAGES;
            uint64_t rem = PAGES - a;
            if (rem > 30) rem = 30;
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            uint64_t n = 1 + (x % rem);
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            enum HoKind k = KINDS[x % 5];
            CHECK(ho_regions_claim(&m, a * P, n * P, k) == HO_OK, "model claim");
            for (uint64_t p = a; p < a + n; ++p) model[p] = (uint32_t)k;
            uint32_t flat[PAGES] = {};
            for (size_t i = 0; i < m.n; ++i) {
                for (uint64_t p = m.list[i].base / P; p < ho_region_end(m.list[i]) / P; ++p) {
                    flat[p] = (uint32_t)m.list[i].kind;
                }
                if (i + 1 < m.n) {
                    CHECK(ho_region_end(m.list[i]) <= m.list[i + 1].base, "sorted");
                    CHECK(ho_region_end(m.list[i]) < m.list[i + 1].base || m.list[i].kind != m.list[i + 1].kind, "merged");
                }
            }
            CHECK(memcmp(flat, model, sizeof(flat)) == 0, "model match");
        }
    }
}

static void test_fuzz(void) {
    uint8_t base[16384];
    size_t blen = make_good(base);
    uint8_t b[16384];
    uint64_t x = 0x2545'f491'4f6c'dd1dULL;
    static constexpr uint64_t EDGE[] = {
        0,
        1,
        4095,
        4096,
        UINT32_MAX,
        UINT64_MAX,
        UINT64_MAX - 4095,
        1ULL << 63,
        0x4a00'0000,
        0x4b00'0000,
    };
    uint64_t ok = 0, refused = 0;
    for (int iter = 0; iter < 500'000; ++iter) {
        memcpy(b, base, blen);
        size_t cur_len = blen;
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        uint64_t mods = 1 + (x % 3);
        for (uint64_t m = 0; m < mods; ++m) {
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            size_t at = (size_t)(x % (blen - 8)) & ~(size_t)7;
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            uint64_t kind = x % 3;
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            if (kind == 0) {
                set64(b, at, EDGE[x % (sizeof(EDGE) / sizeof(EDGE[0]))]);
            } else if (kind == 1) {
                size_t bi = (size_t)(x % 8);
                x ^= x << 13;
                x ^= x >> 7;
                x ^= x << 17;
                b[at + bi] ^= (uint8_t)(1u << (x % 8));
            } else {
                uint64_t v = get64(b, at);
                set64(b, at, v + (x % 3) * 4096ULL - 4096ULL);
            }
        }
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        if ((x % 16) == 0) {
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            cur_len = (size_t)(x % blen);
        }
        HoHandoff h = {};
        if (ho_parse(b, cur_len, &h) != HO_OK) {
            ++refused;
        } else {
            ++ok;
            uint64_t end = 0;
            size_t ho_cnt = 0;
            bool stack_ok = false;
            for (size_t i = 0; i < h.count; ++i) {
                HoRegion r = ho_region_at(&h, i);
                CHECK(r.base >= end && (r.base % P) == 0 && (r.len % P) == 0, "fuzz region");
                end = ho_region_end(r);
                if (r.kind == HO_KIND_HANDOFF) ++ho_cnt;
                if (r.kind == HO_KIND_STACK && end == h.stack_top) stack_ok = true;
            }
            CHECK(ho_cnt == 1 && stack_ok, "fuzz invariants");
        }
    }
    CHECK(ok > 1000 && refused > 100'000, "fuzz ok=%llu refused=%llu", (unsigned long long)ok, (unsigned long long)refused);
}

int main(void) {
    test_good();
    test_counter_seed();
    test_rules();
    test_claims();
    test_page_model();
    test_fuzz();
    if (g_fails == 0) {
        printf("handoff: all tests passed\n");
        return 0;
    }
    fprintf(stderr, "handoff: %d failures\n", g_fails);
    return 1;
}
