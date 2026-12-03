// SPDX-License-Identifier: BSD-2-Clause
// Loader-to-kernel handoff format, parser, and region builder. Freestanding C23.
#include "handoff.h"

static inline uint32_t u32_at(const uint8_t *b, size_t at) {
    return (uint32_t)b[at] | ((uint32_t)b[at + 1] << 8) |
           ((uint32_t)b[at + 2] << 16) | ((uint32_t)b[at + 3] << 24);
}

static inline uint64_t u64_at(const uint8_t *b, size_t at) {
    return (uint64_t)u32_at(b, at) | ((uint64_t)u32_at(b, at + 4) << 32);
}

static inline void put_u32(uint8_t *b, size_t at, uint32_t v) {
    b[at] = (uint8_t)v;
    b[at + 1] = (uint8_t)(v >> 8);
    b[at + 2] = (uint8_t)(v >> 16);
    b[at + 3] = (uint8_t)(v >> 24);
}

static inline void put_u64(uint8_t *b, size_t at, uint64_t v) {
    put_u32(b, at, (uint32_t)v);
    put_u32(b, at + 4, (uint32_t)(v >> 32));
}

static inline bool paged(uint64_t x) {
    return (x % HO_PAGE) == 0;
}

static inline bool checked_add_u64(uint64_t a, uint64_t b, uint64_t *out) {
    if (a > UINT64_MAX - b) return false;
    *out = a + b;
    return true;
}

static inline bool valid_kind(uint32_t v, enum HoKind *out) {
    if (v < (uint32_t)HO_KIND_FREE || v > (uint32_t)HO_KIND_UNUSABLE) return false;
    if (out) *out = (enum HoKind)v;
    return true;
}

static inline bool is_magic(const uint8_t *b) {
    return b[0] == 'V' && b[1] == 'H' && b[2] == 'N' && b[3] == 'D';
}

enum HoBad ho_length_of(const uint8_t *start, size_t len, size_t *out_len) {
    if (len < 16) return HO_BAD_SHORT;
    if (!is_magic(start)) return HO_BAD_MAGIC;
    uint64_t n = u64_at(start, 8);
    if (n > (uint64_t)(HO_HEADER + HO_MAX_REGIONS * HO_REGION_BYTES)) return HO_BAD_LENGTH;
    if (out_len) *out_len = (size_t)n;
    return HO_OK;
}

HoRegion ho_region_at(const HoHandoff *h, size_t idx) {
    size_t at = HO_HEADER + idx * HO_REGION_BYTES;
    return (HoRegion){
        .base = u64_at(h->bytes, at),
        .len = u64_at(h->bytes, at + 8),
        .kind = (enum HoKind)u32_at(h->bytes, at + 16),
    };
}

static bool find_holding(const HoHandoff *h, uint64_t addr, HoRegion *out) {
    for (size_t i = 0; i < h->count; ++i) {
        HoRegion r = ho_region_at(h, i);
        if (addr >= r.base && addr < ho_region_end(r)) {
            if (out) *out = r;
            return true;
        }
    }
    return false;
}

static bool is_table_kind(enum HoKind k) {
    return k == HO_KIND_TABLES || k == HO_KIND_RESERVED || k == HO_KIND_RUNTIME;
}

enum HoBad ho_parse(const uint8_t *bytes, size_t len, HoHandoff *out) {
    if (len < HO_HEADER) return HO_BAD_SHORT;
    if (!is_magic(bytes)) return HO_BAD_MAGIC;
    if (u32_at(bytes, 4) != HO_VERSION) return HO_BAD_VERSION;
    if (u64_at(bytes, 8) != (uint64_t)len) return HO_BAD_LENGTH;
    for (size_t i = 108; i < HO_HEADER; ++i) {
        if (bytes[i] != 0) return HO_BAD_RESERVED;
    }
    uint32_t count32 = u32_at(bytes, 104);
    if (count32 > HO_MAX_REGIONS) return HO_BAD_TOO_MANY;
    size_t count = (size_t)count32;
    if (len != HO_HEADER + count * HO_REGION_BYTES) return HO_BAD_LENGTH;

    HoHandoff h = {
        .bytes = bytes,
        .len = len,
        .count = count,
        .entropy = u32_at(bytes, 48),
        .level = u32_at(bytes, 52),
        .rsdp = u64_at(bytes, 64),
        .dtb = u64_at(bytes, 72),
        .bundle = u64_at(bytes, 80),
        .bundle_len = u64_at(bytes, 88),
        .stack_top = u64_at(bytes, 96),
    };
    bool seed_zero = true;
    for (size_t i = 0; i < 32; ++i) {
        h.seed[i] = bytes[16 + i];
        if (h.seed[i] != 0) seed_zero = false;
    }
    if (h.level != 1 && h.level != 2) return HO_BAD_LEVEL;
    if (h.entropy == 0 ||
        (h.entropy & ~(HO_FROM_FIRMWARE | HO_FROM_CPU | HO_FROM_COUNTER)) != 0 ||
        seed_zero) {
        return HO_BAD_SEED;
    }

    bool has_last = false;
    HoRegion last = {};
    size_t bundles = 0, handoffs = 0, stacks = 0, kernels = 0;

    for (size_t i = 0; i < count; ++i) {
        size_t at = HO_HEADER + i * HO_REGION_BYTES;
        if (u32_at(bytes, at + 20) != 0) return HO_BAD_RESERVED;
        uint64_t base = u64_at(bytes, at);
        uint64_t rlen = u64_at(bytes, at + 8);
        enum HoKind kind = HO_KIND_FREE;
        if (!valid_kind(u32_at(bytes, at + 16), &kind)) return HO_BAD_UNKNOWN_KIND;
        if (rlen == 0) return HO_BAD_EMPTY;
        if (!paged(base) || !paged(rlen)) return HO_BAD_UNALIGNED;
        uint64_t end = 0;
        if (!checked_add_u64(base, rlen, &end)) return HO_BAD_OUT_OF_RANGE;
        HoRegion r = { .base = base, .len = rlen, .kind = kind };
        if (has_last) {
            if (r.base < ho_region_end(last)) return HO_BAD_OVERLAP;
            if (r.base == ho_region_end(last) && r.kind == last.kind) return HO_BAD_NOT_MERGED;
        }
        switch (kind) {
        case HO_KIND_BUNDLE: ++bundles; break;
        case HO_KIND_HANDOFF: ++handoffs; break;
        case HO_KIND_STACK: ++stacks; break;
        case HO_KIND_KERNEL: ++kernels; break;
        case HO_KIND_FREE:
        case HO_KIND_TABLES:
        case HO_KIND_RESERVED:
        case HO_KIND_RUNTIME:
        case HO_KIND_UNUSABLE: break;
        }
        last = r;
        has_last = true;
    }
    if (bundles != 1 || handoffs != 1 || stacks != 1 || kernels == 0) return HO_BAD_COUNT;

    uint64_t me = u64_at(bytes, 56);
    HoRegion r = {};
    uint64_t me_end = 0;
    if (!find_holding(&h, me, &r) || r.kind != HO_KIND_HANDOFF ||
        !checked_add_u64(me, (uint64_t)len, &me_end) || me_end > ho_region_end(r)) {
        return HO_BAD_MISPLACED;
    }

    uint64_t b_end = 0;
    if (!checked_add_u64(h.bundle, h.bundle_len, &b_end)) return HO_BAD_OUT_OF_RANGE;
    if (h.bundle_len == 0 || !find_holding(&h, h.bundle, &r) ||
        r.kind != HO_KIND_BUNDLE || b_end > ho_region_end(r)) {
        return HO_BAD_MISPLACED;
    }

    if (h.stack_top == 0 || !find_holding(&h, h.stack_top - 1, &r) ||
        r.kind != HO_KIND_STACK || ho_region_end(r) != h.stack_top) {
        return HO_BAD_MISPLACED;
    }
    if ((h.stack_top % 16) != 0) return HO_BAD_UNALIGNED;

    if (h.rsdp != 0 && (!find_holding(&h, h.rsdp, &r) || !is_table_kind(r.kind))) {
        return HO_BAD_MISPLACED;
    }
    if (h.dtb != 0 && (!find_holding(&h, h.dtb, &r) || !is_table_kind(r.kind))) {
        return HO_BAD_MISPLACED;
    }

    if (out) *out = h;
    return HO_OK;
}

bool ho_strong(const HoHandoff *h) {
    return (h->entropy & (HO_FROM_FIRMWARE | HO_FROM_CPU)) != 0;
}

uint64_t ho_free_bytes(const HoHandoff *h) {
    uint64_t sum = 0;
    for (size_t i = 0; i < h->count; ++i) {
        HoRegion r = ho_region_at(h, i);
        if (r.kind == HO_KIND_FREE) sum += r.len;
    }
    return sum;
}

void ho_regions_init(HoRegions *m) {
    m->n = 0;
}

static enum HoBad regions_insert(HoRegions *m, size_t at, HoRegion r) {
    if (m->n == HO_MAX_REGIONS) return HO_BAD_TOO_MANY;
    for (size_t i = m->n; i > at; --i) {
        m->list[i] = m->list[i - 1];
    }
    m->list[at] = r;
    ++m->n;
    return HO_OK;
}

static void regions_remove(HoRegions *m, size_t at) {
    for (size_t i = at; i + 1 < m->n; ++i) {
        m->list[i] = m->list[i + 1];
    }
    --m->n;
}

static void regions_merge_at(HoRegions *m, size_t at) {
    if (at + 1 < m->n &&
        ho_region_end(m->list[at]) == m->list[at + 1].base &&
        m->list[at].kind == m->list[at + 1].kind) {
        m->list[at].len += m->list[at + 1].len;
        regions_remove(m, at + 1);
    }
}

enum HoBad ho_regions_claim(HoRegions *m, uint64_t base, uint64_t len, enum HoKind kind) {
    if (len == 0) return HO_BAD_EMPTY;
    if (!paged(base) || !paged(len)) return HO_BAD_UNALIGNED;
    uint64_t end = 0;
    if (!checked_add_u64(base, len, &end)) return HO_BAD_OUT_OF_RANGE;

    size_t i = 0;
    while (i < m->n) {
        HoRegion r = m->list[i];
        if (ho_region_end(r) <= base) {
            ++i;
            continue;
        }
        if (r.base >= end) break;
        regions_remove(m, i);
        if (r.base < base) {
            enum HoBad err = regions_insert(m, i, (HoRegion){ r.base, base - r.base, r.kind });
            if (err != HO_OK) return err;
            ++i;
        }
        if (ho_region_end(r) > end) {
            enum HoBad err = regions_insert(m, i, (HoRegion){ end, ho_region_end(r) - end, r.kind });
            if (err != HO_OK) return err;
            ++i;
        }
    }

    size_t at = 0;
    while (at < m->n && m->list[at].base < base) ++at;
    enum HoBad err = regions_insert(m, at, (HoRegion){ base, len, kind });
    if (err != HO_OK) return err;
    regions_merge_at(m, at);
    if (at > 0) regions_merge_at(m, at - 1);
    return HO_OK;
}

enum HoBad ho_write(uint8_t *out, size_t out_cap, const HoFacts *f, const HoRegions *map, size_t *out_len) {
    size_t n = HO_HEADER + map->n * HO_REGION_BYTES;
    if (out_cap < n) return HO_BAD_SHORT;
    for (size_t i = 0; i < n; ++i) out[i] = 0;
    out[0] = 'V';
    out[1] = 'H';
    out[2] = 'N';
    out[3] = 'D';
    put_u32(out, 4, HO_VERSION);
    put_u64(out, 8, (uint64_t)n);
    for (size_t i = 0; i < 32; ++i) out[16 + i] = f->seed[i];
    put_u32(out, 48, f->entropy);
    put_u32(out, 52, f->level);
    put_u64(out, 56, f->at);
    put_u64(out, 64, f->rsdp);
    put_u64(out, 72, f->dtb);
    put_u64(out, 80, f->bundle);
    put_u64(out, 88, f->bundle_len);
    put_u64(out, 96, f->stack_top);
    put_u32(out, 104, (uint32_t)map->n);
    for (size_t i = 0; i < map->n; ++i) {
        size_t at = HO_HEADER + i * HO_REGION_BYTES;
        put_u64(out, at, map->list[i].base);
        put_u64(out, at + 8, map->list[i].len);
        put_u32(out, at + 16, (uint32_t)map->list[i].kind);
    }
    enum HoBad err = ho_parse(out, n, nullptr);
    if (err != HO_OK) return err;
    if (out_len) *out_len = n;
    return HO_OK;
}
