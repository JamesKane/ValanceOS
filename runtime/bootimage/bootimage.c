// SPDX-License-Identifier: BSD-2-Clause
// Boot image and bundle parser. Freestanding C23.
#include "bootimage.h"

static inline uint32_t u32_at(const uint8_t *b, size_t at) {
    return (uint32_t)b[at] | ((uint32_t)b[at + 1] << 8) |
           ((uint32_t)b[at + 2] << 16) | ((uint32_t)b[at + 3] << 24);
}

static inline uint64_t u64_at(const uint8_t *b, size_t at) {
    return (uint64_t)u32_at(b, at) | ((uint64_t)u32_at(b, at + 4) << 32);
}

static inline bool is_zero(const uint8_t *b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (b[i] != 0) return false;
    }
    return true;
}

static inline bool paged(uint64_t x) {
    return (x % BI_PAGE) == 0;
}

static inline bool checked_add_u64(uint64_t a, uint64_t b, uint64_t *out) {
    if (a > UINT64_MAX - b) return false;
    *out = a + b;
    return true;
}

static inline uint64_t align_up_page(uint64_t x) {
    return (x + BI_PAGE - 1) & ~(BI_PAGE - 1);
}

static inline bool bytes_eq(const uint8_t *a, const uint8_t *b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (a[i] != b[i]) return false;
    }
    return true;
}

static inline int bytes_cmp(const uint8_t *a, size_t alen, const uint8_t *b, size_t blen) {
    size_t n = alen < blen ? alen : blen;
    for (size_t i = 0; i < n; ++i) {
        if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    }
    if (alen == blen) return 0;
    return alen < blen ? -1 : 1;
}

static inline size_t cstr_len(const char *s) {
    size_t n = 0;
    while (s[n] != '\0') ++n;
    return n;
}

static enum BiBad check_text(const uint8_t *b, size_t len) {
    size_t n = len;
    for (size_t i = 0; i < len; ++i) {
        if (b[i] == 0) {
            n = i;
            break;
        }
    }
    if (n == 0) return BI_BAD_NAME;
    if (!is_zero(b + n, len - n)) return BI_BAD_NAME;
    for (size_t i = 0; i < n; ++i) {
        if (b[i] < 0x21u || b[i] > 0x7eu) return BI_BAD_NAME;
    }
    return BI_OK;
}

static BiStr name_of(const uint8_t *b, size_t len) {
    size_t n = len;
    for (size_t i = 0; i < len; ++i) {
        if (b[i] == 0) {
            n = i;
            break;
        }
    }
    return (BiStr){ .ptr = (const char *)b, .len = n };
}

BiSegment bi_image_segment(const BiImage *img, size_t idx) {
    size_t at = BI_IMAGE_HEADER + idx * BI_SEGMENT_BYTES;
    return (BiSegment){
        .va = u64_at(img->bytes, at),
        .mem_len = u64_at(img->bytes, at + 8),
        .file_off = u64_at(img->bytes, at + 16),
        .file_len = u64_at(img->bytes, at + 24),
        .flags = u32_at(img->bytes, at + 32),
    };
}

const uint8_t *bi_image_payload(const BiImage *img, const BiSegment *seg, size_t *out_len) {
    uint64_t end = 0;
    if (!checked_add_u64(seg->file_off, seg->file_len, &end) || end > img->len) {
        if (out_len) *out_len = 0;
        return nullptr;
    }
    if (out_len) *out_len = (size_t)seg->file_len;
    return img->bytes + (size_t)seg->file_off;
}

enum BiBad bi_image_parse(const uint8_t *bytes, size_t len, BiImage *out) {
    static constexpr uint8_t MAGIC[4] = { 'V', 'I', 'M', 'G' };
    if (len < BI_IMAGE_HEADER) return BI_BAD_SHORT;
    if (!bytes_eq(bytes, MAGIC, 4)) return BI_BAD_MAGIC;
    if (u32_at(bytes, 4) != BI_VERSION) return BI_BAD_VERSION;
    if (u64_at(bytes, 8) != (uint64_t)len) return BI_BAD_LENGTH;
    if (!is_zero(bytes + 36, BI_IMAGE_HEADER - 36)) return BI_BAD_RESERVED;
    uint32_t count32 = u32_at(bytes, 32);
    if (count32 > BI_MAX_SEGMENTS) return BI_BAD_TOO_MANY;
    if (count32 == 0) return BI_BAD_EMPTY;
    size_t count = (size_t)count32;
    size_t table_end = BI_IMAGE_HEADER + count * BI_SEGMENT_BYTES;
    if (len < table_end) return BI_BAD_SHORT;
    uint64_t entry = u64_at(bytes, 16);
    uint64_t stack = u64_at(bytes, 24);
    if (stack == 0 || !paged(stack) || stack > BI_MAX_STACK) return BI_BAD_STACK;

    BiImage img = { .bytes = bytes, .len = len, .count = count, .entry = entry, .stack = stack };
    uint64_t last_end = BI_PAGE;
    uint64_t next_file = align_up_page((uint64_t)table_end);
    bool entered = false;

    for (size_t i = 0; i < count; ++i) {
        size_t raw = BI_IMAGE_HEADER + BI_SEGMENT_BYTES * i;
        if (!is_zero(bytes + raw + 36, 4)) return BI_BAD_RESERVED;
        BiSegment s = bi_image_segment(&img, i);
        if (s.mem_len == 0) return BI_BAD_EMPTY;
        if (!paged(s.va) || !paged(s.file_off)) return BI_BAD_UNALIGNED;
        uint64_t end = 0;
        if (!checked_add_u64(s.va, s.mem_len, &end)) return BI_BAD_OUT_OF_RANGE;
        if (s.va < BI_PAGE || end > BI_USER_TOP) return BI_BAD_NOT_USER;
        if (s.file_len > s.mem_len) return BI_BAD_TOO_LONG;
        uint64_t file_end = 0;
        if (!checked_add_u64(s.file_off, s.file_len, &file_end)) return BI_BAD_OUT_OF_RANGE;
        if (file_end > (uint64_t)len) return BI_BAD_OUT_OF_RANGE;
        if ((s.flags & ~(BI_READ | BI_WRITE | BI_EXEC)) != 0 ||
            (s.flags & (BI_READ | BI_EXEC)) == 0 ||
            (s.flags & (BI_WRITE | BI_EXEC)) == (BI_WRITE | BI_EXEC)) {
            return BI_BAD_FLAGS;
        }
        if (s.va < last_end || s.file_off < next_file) return BI_BAD_OVERLAP;
        last_end = align_up_page(end);
        next_file = align_up_page(file_end);
        if ((s.flags & BI_EXEC) != 0 && entry >= s.va && (entry - s.va) < s.file_len) {
            entered = true;
        }
    }
    if (!entered) return BI_BAD_ENTRY;
    if (next_file != (uint64_t)len) return BI_BAD_LENGTH;
    if (out) *out = img;
    return BI_OK;
}

enum BiBad bi_bundle_parse(const uint8_t *bytes, size_t len, BiBundle *out) {
    static constexpr uint8_t MAGIC[4] = { 'V', 'B', 'N', 'D' };
    if (len < BI_BUNDLE_HEADER) return BI_BAD_SHORT;
    if (!bytes_eq(bytes, MAGIC, 4)) return BI_BAD_MAGIC;
    if (u32_at(bytes, 4) != BI_VERSION) return BI_BAD_VERSION;
    if (u64_at(bytes, 40) != (uint64_t)len) return BI_BAD_LENGTH;
    uint8_t digest[32];
    bi_sha256(bytes + 40, len - 40, digest);
    if (!bytes_eq(digest, bytes + 8, 32)) return BI_BAD_DIGEST;
    if (!is_zero(bytes + 52, 4) || !is_zero(bytes + 72, BI_BUNDLE_HEADER - 72)) return BI_BAD_RESERVED;
    uint32_t count32 = u32_at(bytes, 48);
    if (count32 > BI_MAX_IMAGES) return BI_BAD_TOO_MANY;
    if (count32 == 0) return BI_BAD_EMPTY;
    size_t count = (size_t)count32;
    size_t dir_end = BI_BUNDLE_HEADER + count * BI_ENTRY_BYTES;
    if (len < dir_end) return BI_BAD_SHORT;
    enum BiBad err = check_text(bytes + 56, BI_CHIP_BYTES);
    if (err != BI_OK) return err;

    uint64_t next = align_up_page((uint64_t)dir_end);
    const uint8_t *last_name = nullptr;
    size_t last_len = 0;

    for (size_t i = 0; i < count; ++i) {
        size_t at = BI_BUNDLE_HEADER + i * BI_ENTRY_BYTES;
        const uint8_t *raw = bytes + at;
        err = check_text(raw, BI_NAME_BYTES);
        if (err != BI_OK) return err;
        if (last_name != nullptr && bytes_cmp(raw, BI_NAME_BYTES, last_name, last_len) <= 0) {
            return BI_BAD_NAME;
        }
        last_name = raw;
        last_len = BI_NAME_BYTES;
        uint64_t off = u64_at(bytes, at + 32);
        uint64_t ilen = u64_at(bytes, at + 40);
        if (!paged(off)) return BI_BAD_UNALIGNED;
        if (off != next) return BI_BAD_OVERLAP;
        uint64_t end = 0;
        if (!checked_add_u64(off, ilen, &end)) return BI_BAD_OUT_OF_RANGE;
        if (end > (uint64_t)len) return BI_BAD_OUT_OF_RANGE;
        err = bi_image_parse(bytes + (size_t)off, (size_t)ilen, nullptr);
        if (err != BI_OK) return err;
        next = align_up_page(end);
    }
    if (next != (uint64_t)len) return BI_BAD_LENGTH;
    if (out) *out = (BiBundle){ .bytes = bytes, .len = len, .count = count };
    return BI_OK;
}

BiStr bi_bundle_chip(const BiBundle *bundle) {
    return name_of(bundle->bytes + 56, BI_CHIP_BYTES);
}

BiStr bi_bundle_name(const BiBundle *bundle, size_t idx) {
    size_t at = BI_BUNDLE_HEADER + idx * BI_ENTRY_BYTES;
    return name_of(bundle->bytes + at, BI_NAME_BYTES);
}

bool bi_bundle_find(const BiBundle *bundle, const char *name, size_t name_len, BiImage *out) {
    for (size_t i = 0; i < bundle->count; ++i) {
        BiStr n = bi_bundle_name(bundle, i);
        if (n.len == name_len && bytes_eq((const uint8_t *)n.ptr, (const uint8_t *)name, name_len)) {
            size_t at = BI_BUNDLE_HEADER + i * BI_ENTRY_BYTES;
            size_t off = (size_t)u64_at(bundle->bytes, at + 32);
            size_t ilen = (size_t)u64_at(bundle->bytes, at + 40);
            return bi_image_parse(bundle->bytes + off, ilen, out) == BI_OK;
        }
    }
    return false;
}

bool bi_bundle_find_cstr(const BiBundle *bundle, const char *name, BiImage *out) {
    return bi_bundle_find(bundle, name, cstr_len(name), out);
}

enum BiBad bi_bundle_for_chip(const BiBundle *bundle, const char *chip, size_t chip_len) {
    BiStr c = bi_bundle_chip(bundle);
    if (c.len == chip_len && bytes_eq((const uint8_t *)c.ptr, (const uint8_t *)chip, chip_len)) {
        return BI_OK;
    }
    return BI_BAD_CHIP;
}

enum BiBad bi_bundle_for_chip_cstr(const BiBundle *bundle, const char *chip) {
    return bi_bundle_for_chip(bundle, chip, cstr_len(chip));
}
