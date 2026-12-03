// SPDX-License-Identifier: BSD-2-Clause
// What the loader hands the kernel: where everything is, what memory is whose,
// and a seed drawn fresh for this boot. Freestanding C23.
#pragma once

#include <stddef.h>
#include <stdint.h>

static constexpr uint32_t HO_VERSION = 1;
static constexpr size_t HO_HEADER = 128;
static constexpr size_t HO_REGION_BYTES = 24;
static constexpr size_t HO_MAX_REGIONS = 512;
static constexpr uint64_t HO_PAGE = 4096;

static constexpr uint32_t HO_FROM_FIRMWARE = 1;
static constexpr uint32_t HO_FROM_CPU = 2;
static constexpr uint32_t HO_FROM_COUNTER = 4;

enum HoKind : uint32_t {
    HO_KIND_FREE = 1,
    HO_KIND_KERNEL = 2,
    HO_KIND_BUNDLE = 3,
    HO_KIND_HANDOFF = 4,
    HO_KIND_STACK = 5,
    HO_KIND_TABLES = 6,
    HO_KIND_RESERVED = 7,
    HO_KIND_RUNTIME = 8,
    HO_KIND_UNUSABLE = 9,
};

enum HoBad : uint32_t {
    HO_OK = 0,
    HO_BAD_SHORT,
    HO_BAD_MAGIC,
    HO_BAD_VERSION,
    HO_BAD_LENGTH,
    HO_BAD_RESERVED,
    HO_BAD_TOO_MANY,
    HO_BAD_UNALIGNED,
    HO_BAD_EMPTY,
    HO_BAD_OUT_OF_RANGE,
    HO_BAD_UNKNOWN_KIND,
    HO_BAD_OVERLAP,
    HO_BAD_NOT_MERGED,
    HO_BAD_LEVEL,
    HO_BAD_SEED,
    HO_BAD_MISPLACED,
    HO_BAD_COUNT,
};

typedef struct {
    uint64_t base;
    uint64_t len;
    enum HoKind kind;
} HoRegion;

static inline uint64_t ho_region_end(HoRegion r) {
    return r.base + r.len;
}

typedef struct {
    const uint8_t *bytes;
    size_t len;
    size_t count;
    uint8_t seed[32];
    uint32_t entropy;
    uint32_t level;
    uint64_t rsdp;
    uint64_t dtb;
    uint64_t bundle;
    uint64_t bundle_len;
    uint64_t stack_top;
} HoHandoff;

typedef struct {
    HoRegion list[HO_MAX_REGIONS];
    size_t n;
} HoRegions;

typedef struct {
    uint8_t seed[32];
    uint32_t entropy;
    uint32_t level;
    uint64_t at;
    uint64_t rsdp;
    uint64_t dtb;
    uint64_t bundle;
    uint64_t bundle_len;
    uint64_t stack_top;
} HoFacts;

enum HoBad ho_length_of(const uint8_t *start, size_t len, size_t *out_len);
enum HoBad ho_parse(const uint8_t *bytes, size_t len, HoHandoff *out);
HoRegion ho_region_at(const HoHandoff *h, size_t idx);
bool ho_strong(const HoHandoff *h);
uint64_t ho_free_bytes(const HoHandoff *h);

void ho_regions_init(HoRegions *m);
enum HoBad ho_regions_claim(HoRegions *m, uint64_t base, uint64_t len, enum HoKind kind);
enum HoBad ho_write(uint8_t *out, size_t out_cap, const HoFacts *f, const HoRegions *map, size_t *out_len);
