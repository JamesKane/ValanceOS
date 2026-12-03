// SPDX-License-Identifier: BSD-2-Clause
// Unit tests for runtime/bootimage (port of tests/format.rs).
#include "write.h"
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

static void hex_of(const uint8_t d[32], char out[65]) {
    static constexpr char HEX[] = "0123456789abcdef";
    for (size_t i = 0; i < 32; ++i) {
        out[i * 2] = HEX[d[i] >> 4];
        out[i * 2 + 1] = HEX[d[i] & 0xf];
    }
    out[64] = '\0';
}

static uint8_t TEXT[100];

static uint8_t *make_good(size_t *out_len) {
    static constexpr uint8_t DATA[] = { 1, 2, 3 };
    BiPart parts[2] = {
        { .va = 0x10000, .mem_len = 0x1000, .flags = BI_READ | BI_EXEC, .data = TEXT, .data_len = sizeof(TEXT) },
        { .va = 0x20000, .mem_len = 0x3000, .flags = BI_READ | BI_WRITE, .data = DATA, .data_len = sizeof(DATA) },
    };
    uint8_t *buf = nullptr;
    enum BiBad err = bi_write_image(0x10010, 0x4000, parts, 2, &buf, out_len);
    CHECK(err == BI_OK, "make_good failed: %u", err);
    return buf;
}

static uint8_t *make_good_bundle(size_t *out_len) {
    size_t ilen = 0;
    uint8_t *img = make_good(&ilen);
    BiBundleInput inputs[3] = {
        { .name = "drv_dpu", .data = img, .data_len = ilen },
        { .name = "srv_power", .data = img, .data_len = ilen },
        { .name = "drv_vpu", .data = img, .data_len = ilen },
    };
    uint8_t *buf = nullptr;
    enum BiBad err = bi_write_bundle("sky1", inputs, 3, &buf, out_len);
    CHECK(err == BI_OK, "make_good_bundle failed: %u", err);
    free(img);
    return buf;
}

static void test_sha256(void) {
    uint8_t d[32];
    char h[65];

    bi_sha256((const uint8_t *)"", 0, d);
    hex_of(d, h);
    CHECK(strcmp(h, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0, "sha256 empty");

    bi_sha256((const uint8_t *)"abc", 3, d);
    hex_of(d, h);
    CHECK(strcmp(h, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0, "sha256 abc");

    const char *s = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    bi_sha256((const uint8_t *)s, strlen(s), d);
    hex_of(d, h);
    CHECK(strcmp(h, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1") == 0, "sha256 long");

    uint8_t *million = malloc(1'000'000);
    memset(million, 'a', 1'000'000);
    bi_sha256(million, 1'000'000, d);
    hex_of(d, h);
    CHECK(strcmp(h, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0") == 0, "sha256 1M");
    free(million);

    struct {
        size_t n;
        const char *want;
    } edges[4] = {
        { 55, "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318" },
        { 56, "b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a" },
        { 63, "7d3e74a05d7db15bce4ad9ec0658ea98e3f06eeecf16b4c6fff2da457ddc2f34" },
        { 64, "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb" },
    };
    uint8_t buf[64];
    memset(buf, 'a', sizeof(buf));
    for (size_t i = 0; i < 4; ++i) {
        bi_sha256(buf, edges[i].n, d);
        hex_of(d, h);
        CHECK(strcmp(h, edges[i].want) == 0, "sha256 edge %zu", edges[i].n);
    }
}

static void test_good_image(void) {
    size_t len = 0;
    uint8_t *b = make_good(&len);
    BiImage img = {};
    CHECK(bi_image_parse(b, len, &img) == BI_OK, "parse good");
    CHECK(img.entry == 0x10010 && img.stack == 0x4000, "entry/stack");
    CHECK(img.count == 2, "count");
    BiSegment s0 = bi_image_segment(&img, 0);
    BiSegment s1 = bi_image_segment(&img, 1);
    size_t plen = 0;
    const uint8_t *p0 = bi_image_payload(&img, &s0, &plen);
    CHECK(plen == sizeof(TEXT) && memcmp(p0, TEXT, sizeof(TEXT)) == 0, "payload 0");
    const uint8_t *p1 = bi_image_payload(&img, &s1, &plen);
    static constexpr uint8_t D1[] = { 1, 2, 3 };
    CHECK(plen == 3 && memcmp(p1, D1, 3) == 0, "payload 1");
    CHECK(s1.va == 0x20000 && s1.mem_len == 0x3000 && s1.flags == (BI_READ | BI_WRITE), "s1 fields");
    CHECK(len % BI_PAGE == 0, "page aligned");
    free(b);
}

#define CHECK_IMG_ERR(mut, want) \
    do { \
        size_t _n = 0; \
        uint8_t *_b = make_good(&_n); \
        { mut; } \
        enum BiBad _e = bi_image_parse(_b, _n, nullptr); \
        CHECK(_e == (want), "expected %u got %u", (unsigned)(want), (unsigned)_e); \
        free(_b); \
    } while (0)

static void test_image_rules(void) {
    static constexpr size_t S0 = BI_IMAGE_HEADER;
    static constexpr size_t S1 = BI_IMAGE_HEADER + BI_SEGMENT_BYTES;
    CHECK(bi_image_parse((const uint8_t *)"", 0, nullptr) == BI_BAD_SHORT, "empty");
    CHECK_IMG_ERR(_n = 40, BI_BAD_SHORT);
    CHECK_IMG_ERR(_b[0] = 'X', BI_BAD_MAGIC);
    CHECK_IMG_ERR(set32(_b, 4, 2), BI_BAD_VERSION);
    CHECK_IMG_ERR(set64(_b, 8, 1), BI_BAD_LENGTH);
    CHECK_IMG_ERR({ _n = 4096; set64(_b, 8, 4096); }, BI_BAD_OUT_OF_RANGE);
    CHECK_IMG_ERR({ _b = realloc(_b, _n + 4096); memset(_b + _n, 0, 4096); _n += 4096; set64(_b, 8, _n); }, BI_BAD_LENGTH);
    CHECK_IMG_ERR(_b[40] = 1, BI_BAD_RESERVED);
    CHECK_IMG_ERR(_b[S0 + 36] = 1, BI_BAD_RESERVED);
    CHECK_IMG_ERR(_b[S1 + 39] = 1, BI_BAD_RESERVED);
    CHECK_IMG_ERR(set32(_b, 32, 0), BI_BAD_EMPTY);
    CHECK_IMG_ERR(set32(_b, 32, 17), BI_BAD_TOO_MANY);
    CHECK_IMG_ERR(set32(_b, 32, UINT32_MAX), BI_BAD_TOO_MANY);
    CHECK_IMG_ERR(set64(_b, 24, 0), BI_BAD_STACK);
    CHECK_IMG_ERR(set64(_b, 24, 100), BI_BAD_STACK);
    CHECK_IMG_ERR(set64(_b, 24, BI_MAX_STACK + BI_PAGE), BI_BAD_STACK);
    CHECK_IMG_ERR(set64(_b, S0 + 8, 0), BI_BAD_EMPTY);
    CHECK_IMG_ERR(set64(_b, S0, 0x10001), BI_BAD_UNALIGNED);
    CHECK_IMG_ERR(set64(_b, S0 + 16, 0x1001), BI_BAD_UNALIGNED);
    CHECK_IMG_ERR(set64(_b, S0, 0), BI_BAD_NOT_USER);
    CHECK_IMG_ERR(set64(_b, S1, BI_USER_TOP - BI_PAGE), BI_BAD_NOT_USER);
    CHECK_IMG_ERR(set64(_b, S1 + 8, UINT64_MAX), BI_BAD_OUT_OF_RANGE);
    CHECK_IMG_ERR(set64(_b, S0 + 24, 0x1001), BI_BAD_TOO_LONG);
    CHECK_IMG_ERR({ set64(_b, S1 + 8, 1ULL << 20); set64(_b, S1 + 24, 1ULL << 20); }, BI_BAD_OUT_OF_RANGE);
    CHECK_IMG_ERR(set64(_b, S1 + 16, UINT64_MAX - 4095), BI_BAD_OUT_OF_RANGE);
    CHECK_IMG_ERR(set32(_b, S0 + 32, BI_READ | BI_WRITE | BI_EXEC), BI_BAD_FLAGS);
    CHECK_IMG_ERR(set32(_b, S1 + 32, BI_WRITE), BI_BAD_FLAGS);
    CHECK_IMG_ERR(set32(_b, S0 + 32, BI_READ | BI_EXEC | 8), BI_BAD_FLAGS);
    CHECK_IMG_ERR(set32(_b, S0 + 32, 0), BI_BAD_FLAGS);
    CHECK_IMG_ERR(set64(_b, S1, 0x10000), BI_BAD_OVERLAP);
    CHECK_IMG_ERR(set64(_b, S1, 0x8000), BI_BAD_OVERLAP);
    CHECK_IMG_ERR(set64(_b, S1 + 16, 0x1000), BI_BAD_OVERLAP);
    CHECK_IMG_ERR(set64(_b, 16, 0x20000), BI_BAD_ENTRY);
    CHECK_IMG_ERR(set64(_b, 16, 0x10000 + 100), BI_BAD_ENTRY);
    CHECK_IMG_ERR(set64(_b, 16, 0), BI_BAD_ENTRY);

    // Page rounding
    static constexpr uint8_t Z8[8] = {};
    BiPart rp[2] = {
        { .va = 0x10000, .mem_len = 0x800, .flags = BI_READ | BI_EXEC, .data = Z8, .data_len = 8 },
        { .va = 0x11000, .mem_len = 0x800, .flags = BI_READ | BI_WRITE, .data = nullptr, .data_len = 0 },
    };
    uint8_t *rb = nullptr;
    size_t rn = 0;
    CHECK(bi_write_image(0x10000, 0x1000, rp, 2, &rb, &rn) == BI_OK, "rounding ok");
    set64(rb, S0 + 8, 0x1800);
    CHECK(bi_image_parse(rb, rn, nullptr) == BI_BAD_OVERLAP, "rounding overlap");
    free(rb);
}

#define CHECK_BND_ERR(mut, want) \
    do { \
        size_t _n = 0; \
        uint8_t *_b = make_good_bundle(&_n); \
        { mut; } \
        uint8_t _d[32]; \
        bi_sha256(_b + 40, _n - 40, _d); \
        memcpy(_b + 8, _d, 32); \
        enum BiBad _e = bi_bundle_parse(_b, _n, nullptr); \
        CHECK(_e == (want), "bundle expected %u got %u", (unsigned)(want), (unsigned)_e); \
        free(_b); \
    } while (0)

static void test_bundle(void) {
    size_t ilen = 0;
    uint8_t *img = make_good(&ilen);
    BiBundleInput in1[2] = { { "drv_dpu", img, ilen }, { "srv_power", img, ilen } };
    BiBundleInput in2[2] = { { "srv_power", img, ilen }, { "drv_dpu", img, ilen } };
    uint8_t *a = nullptr, *b = nullptr;
    size_t al = 0, bl = 0;
    CHECK(bi_write_bundle("sky1", in1, 2, &a, &al) == BI_OK, "bundle a");
    CHECK(bi_write_bundle("sky1", in2, 2, &b, &bl) == BI_OK, "bundle b");
    CHECK(al == bl && memcmp(a, b, al) == 0, "reproducible");
    BiBundle bnd = {};
    CHECK(bi_bundle_parse(a, al, &bnd) == BI_OK, "parse bundle");
    BiStr chip = bi_bundle_chip(&bnd);
    CHECK(chip.len == 4 && memcmp(chip.ptr, "sky1", 4) == 0, "chip");
    CHECK(bnd.count == 2, "bnd count");
    BiStr n0 = bi_bundle_name(&bnd, 0);
    BiStr n1 = bi_bundle_name(&bnd, 1);
    CHECK(n0.len == 7 && memcmp(n0.ptr, "drv_dpu", 7) == 0, "name 0");
    CHECK(n1.len == 9 && memcmp(n1.ptr, "srv_power", 9) == 0, "name 1");
    BiImage found = {};
    CHECK(bi_bundle_find_cstr(&bnd, "srv_power", &found) && found.entry == 0x10010, "find");
    CHECK(!bi_bundle_find_cstr(&bnd, "nothing", &found), "find missing");
    CHECK(bi_bundle_for_chip_cstr(&bnd, "sky1") == BI_OK, "for_chip ok");
    CHECK(bi_bundle_for_chip_cstr(&bnd, "k3") == BI_BAD_CHIP, "for_chip bad");
    free(a);
    free(b);

    static constexpr size_t E0 = BI_BUNDLE_HEADER;
    static constexpr size_t E1 = BI_BUNDLE_HEADER + BI_ENTRY_BYTES;
    uint8_t small[10] = {};
    CHECK(bi_bundle_parse(small, 10, nullptr) == BI_BAD_SHORT, "bundle short");
    CHECK_BND_ERR(_b[0] = 0, BI_BAD_MAGIC);
    CHECK_BND_ERR(set32(_b, 4, 9), BI_BAD_VERSION);
    CHECK_BND_ERR(set64(_b, 40, 1), BI_BAD_LENGTH);
    CHECK_BND_ERR(_b[53] = 1, BI_BAD_RESERVED);
    CHECK_BND_ERR(_b[79] = 1, BI_BAD_RESERVED);
    CHECK_BND_ERR(set32(_b, 48, 0), BI_BAD_EMPTY);
    CHECK_BND_ERR(set32(_b, 48, 65), BI_BAD_TOO_MANY);
    CHECK_BND_ERR(_b[56] = 0, BI_BAD_NAME);
    CHECK_BND_ERR(_b[E0] = 0, BI_BAD_NAME);
    CHECK_BND_ERR(_b[E0 + 2] = 0xff, BI_BAD_NAME);
    CHECK_BND_ERR({ _b[E0 + 7] = 0; _b[E0 + 8] = 'x'; }, BI_BAD_NAME);
    CHECK_BND_ERR(memcpy(_b + E1, _b + E0, 32), BI_BAD_NAME);
    CHECK_BND_ERR({ uint8_t t[32]; memcpy(t, _b + E0, 32); memcpy(_b + E0, _b + E1, 32); memcpy(_b + E1, t, 32); }, BI_BAD_NAME);
    CHECK_BND_ERR(set64(_b, E0 + 32, get64(_b, E0 + 32) + 1), BI_BAD_UNALIGNED);
    CHECK_BND_ERR(set64(_b, E1 + 32, get64(_b, E1 + 32) - 4096), BI_BAD_OVERLAP);
    CHECK_BND_ERR(set64(_b, E0 + 40, UINT64_MAX), BI_BAD_OUT_OF_RANGE);
    CHECK_BND_ERR({ size_t at = ((BI_BUNDLE_HEADER + 3 * BI_ENTRY_BYTES + 4095) & ~4095ULL); _b[at] = 'X'; }, BI_BAD_MAGIC);
    CHECK_BND_ERR({ _b = realloc(_b, _n + 4096); memset(_b + _n, 0, 4096); _n += 4096; set64(_b, 40, _n); }, BI_BAD_LENGTH);

    uint8_t *tmp = nullptr;
    size_t tl = 0;
    CHECK(bi_write_bundle("a-chip-name-that-is-too-long", nullptr, 0, &tmp, &tl) == BI_BAD_CHIP, "long chip");
    BiBundleInput longname = { "nnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnn", img, ilen };
    CHECK(bi_write_bundle("c", &longname, 1, &tmp, &tl) == BI_BAD_NAME, "long name");
    free(img);

    // Digest bit-flip test
    size_t glen = 0;
    uint8_t *good = make_good_bundle(&glen);
    uint8_t *copy = malloc(glen);
    uint64_t x = 0x9e37'79b9'7f4a'7c15ULL;
    for (int i = 0; i < 3000; ++i) {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        memcpy(copy, good, glen);
        size_t at = 8 + ((size_t)(x >> 8) % (glen - 8));
        copy[at] ^= (uint8_t)(1u << (x & 7));
        enum BiBad want = (at >= 40 && at < 48) ? BI_BAD_LENGTH : BI_BAD_DIGEST;
        CHECK(bi_bundle_parse(copy, glen, nullptr) == want, "bitflip at %zu", at);
    }
    free(copy);
    free(good);
}

static void test_fuzz_image(void) {
    size_t blen = 0;
    uint8_t *base = make_good(&blen);
    uint8_t *b = malloc(blen);
    uint64_t x = 0x2545'f491'4f6c'dd1dULL;
    static constexpr uint64_t EDGE[] = {
        0,
        1,
        4095,
        4096,
        4097,
        BI_USER_TOP,
        BI_USER_TOP - 1,
        UINT32_MAX,
        UINT64_MAX,
        UINT64_MAX - 4095,
        1ULL << 63,
    };
    uint64_t ok = 0, refused = 0;
    for (int iter = 0; iter < 1'000'000; ++iter) {
        memcpy(b, base, blen);
        size_t cur_len = blen;
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        uint64_t mods = 1 + (x % 4);
        for (uint64_t m = 0; m < mods; ++m) {
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            size_t at = (size_t)(x % (BI_IMAGE_HEADER + 2 * BI_SEGMENT_BYTES)) & ~(size_t)7;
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
        BiImage img = {};
        if (bi_image_parse(b, cur_len, &img) != BI_OK) {
            ++refused;
        } else {
            ++ok;
            uint64_t end = BI_PAGE;
            bool entered = false;
            for (size_t i = 0; i < img.count; ++i) {
                BiSegment s = bi_image_segment(&img, i);
                CHECK(s.va >= end && (s.va % BI_PAGE) == 0 && s.va + s.mem_len <= BI_USER_TOP, "fuzz bounds");
                CHECK((s.flags & BI_WRITE) == 0 || (s.flags & BI_EXEC) == 0, "fuzz W^X");
                size_t plen = 0;
                (void)bi_image_payload(&img, &s, &plen);
                CHECK((uint64_t)plen == s.file_len, "fuzz payload len");
                end = (s.va + s.mem_len + BI_PAGE - 1) & ~(BI_PAGE - 1);
                if ((s.flags & BI_EXEC) != 0 && img.entry >= s.va && img.entry < s.va + s.file_len) entered = true;
            }
            CHECK(entered, "fuzz entry");
        }
    }
    CHECK(ok > 1000 && refused > 100'000, "fuzz coverage ok=%llu refused=%llu", (unsigned long long)ok, (unsigned long long)refused);
    free(b);
    free(base);
}

int main(void) {
    memset(TEXT, 0xaa, sizeof(TEXT));
    test_sha256();
    test_good_image();
    test_image_rules();
    test_bundle();
    test_fuzz_image();
    if (g_fails == 0) {
        printf("bootimage: all tests passed\n");
        return 0;
    }
    fprintf(stderr, "bootimage: %d failures\n", g_fails);
    return 1;
}
