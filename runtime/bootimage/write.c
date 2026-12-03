// SPDX-License-Identifier: BSD-2-Clause
// Host writer for boot images and bundles.
#include "write.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
} Buf;

static bool buf_reserve(Buf *b, size_t extra) {
    if (b->len + extra <= b->cap) return true;
    size_t ncap = b->cap ? b->cap * 2 : 4096;
    while (ncap < b->len + extra) ncap *= 2;
    uint8_t *p = realloc(b->data, ncap);
    if (!p) return false;
    b->data = p;
    b->cap = ncap;
    return true;
}

static bool buf_push(Buf *b, const void *src, size_t n) {
    if (n == 0) return true;
    if (!buf_reserve(b, n)) return false;
    memcpy(b->data + b->len, src, n);
    b->len += n;
    return true;
}

static bool buf_push_zero(Buf *b, size_t n) {
    if (n == 0) return true;
    if (!buf_reserve(b, n)) return false;
    memset(b->data + b->len, 0, n);
    b->len += n;
    return true;
}

static bool buf_pad_page(Buf *b) {
    size_t rem = b->len % BI_PAGE;
    if (rem == 0) return true;
    return buf_push_zero(b, BI_PAGE - rem);
}

static void put_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void put_u64(uint8_t *p, uint64_t v) {
    put_u32(p, (uint32_t)v);
    put_u32(p + 4, (uint32_t)(v >> 32));
}

static bool buf_push_u32(Buf *b, uint32_t v) {
    uint8_t tmp[4];
    put_u32(tmp, v);
    return buf_push(b, tmp, 4);
}

static bool buf_push_u64(Buf *b, uint64_t v) {
    uint8_t tmp[8];
    put_u64(tmp, v);
    return buf_push(b, tmp, 8);
}

static uint64_t align_up_page(uint64_t x) {
    return (x + BI_PAGE - 1) & ~(BI_PAGE - 1);
}

enum BiBad bi_write_image(uint64_t entry, uint64_t stack,
                          const BiPart *parts, size_t count,
                          uint8_t **out_buf, size_t *out_len) {
    Buf o = {};
    if (!buf_push(&o, "VIMG", 4) ||
        !buf_push_u32(&o, BI_VERSION) ||
        !buf_push_u64(&o, 0) ||
        !buf_push_u64(&o, entry) ||
        !buf_push_u64(&o, stack) ||
        !buf_push_u32(&o, (uint32_t)count) ||
        !buf_push_zero(&o, BI_IMAGE_HEADER - 36)) {
        free(o.data);
        return BI_BAD_OUT_OF_RANGE;
    }

    uint64_t off = align_up_page((uint64_t)(BI_IMAGE_HEADER + count * BI_SEGMENT_BYTES));
    for (size_t i = 0; i < count; ++i) {
        const BiPart *p = &parts[i];
        if (!buf_push_u64(&o, p->va) ||
            !buf_push_u64(&o, p->mem_len) ||
            !buf_push_u64(&o, off) ||
            !buf_push_u64(&o, (uint64_t)p->data_len) ||
            !buf_push_u32(&o, p->flags) ||
            !buf_push_zero(&o, 4)) {
            free(o.data);
            return BI_BAD_OUT_OF_RANGE;
        }
        off = align_up_page(off + (uint64_t)p->data_len);
    }
    if (!buf_pad_page(&o)) {
        free(o.data);
        return BI_BAD_OUT_OF_RANGE;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!buf_push(&o, parts[i].data, parts[i].data_len) || !buf_pad_page(&o)) {
            free(o.data);
            return BI_BAD_OUT_OF_RANGE;
        }
    }
    put_u64(o.data + 8, (uint64_t)o.len);
    enum BiBad err = bi_image_parse(o.data, o.len, nullptr);
    if (err != BI_OK) {
        free(o.data);
        return err;
    }
    *out_buf = o.data;
    *out_len = o.len;
    return BI_OK;
}

static int cmp_input(const void *a, const void *b) {
    const BiBundleInput *ia = *(const BiBundleInput *const *)a;
    const BiBundleInput *ib = *(const BiBundleInput *const *)b;
    return strcmp(ia->name, ib->name);
}

enum BiBad bi_write_bundle(const char *chip,
                           const BiBundleInput *images, size_t count,
                           uint8_t **out_buf, size_t *out_len) {
    size_t chip_len = strlen(chip);
    if (chip_len > BI_CHIP_BYTES) return BI_BAD_CHIP;

    const BiBundleInput **sorted = nullptr;
    if (count > 0) {
        sorted = malloc(count * sizeof(*sorted));
        if (!sorted) return BI_BAD_OUT_OF_RANGE;
        for (size_t i = 0; i < count; ++i) sorted[i] = &images[i];
        qsort(sorted, count, sizeof(*sorted), cmp_input);
    }

    Buf o = {};
    if (!buf_push(&o, "VBND", 4) ||
        !buf_push_u32(&o, BI_VERSION) ||
        !buf_push_zero(&o, BI_BUNDLE_HEADER - 8)) {
        free(sorted);
        free(o.data);
        return BI_BAD_OUT_OF_RANGE;
    }
    put_u32(o.data + 48, (uint32_t)count);
    memcpy(o.data + 56, chip, chip_len);

    uint64_t off = align_up_page((uint64_t)(BI_BUNDLE_HEADER + count * BI_ENTRY_BYTES));
    for (size_t i = 0; i < count; ++i) {
        size_t nlen = strlen(sorted[i]->name);
        if (nlen > BI_NAME_BYTES) {
            free(sorted);
            free(o.data);
            return BI_BAD_NAME;
        }
        uint8_t field[BI_NAME_BYTES] = {};
        memcpy(field, sorted[i]->name, nlen);
        if (!buf_push(&o, field, BI_NAME_BYTES) ||
            !buf_push_u64(&o, off) ||
            !buf_push_u64(&o, (uint64_t)sorted[i]->data_len)) {
            free(sorted);
            free(o.data);
            return BI_BAD_OUT_OF_RANGE;
        }
        off = align_up_page(off + (uint64_t)sorted[i]->data_len);
    }
    if (!buf_pad_page(&o)) {
        free(sorted);
        free(o.data);
        return BI_BAD_OUT_OF_RANGE;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!buf_push(&o, sorted[i]->data, sorted[i]->data_len) || !buf_pad_page(&o)) {
            free(sorted);
            free(o.data);
            return BI_BAD_OUT_OF_RANGE;
        }
    }
    free(sorted);

    put_u64(o.data + 40, (uint64_t)o.len);
    uint8_t d[32];
    bi_sha256(o.data + 40, o.len - 40, d);
    memcpy(o.data + 8, d, 32);

    enum BiBad err = bi_bundle_parse(o.data, o.len, nullptr);
    if (err != BI_OK) {
        free(o.data);
        return err;
    }
    *out_buf = o.data;
    *out_len = o.len;
    return BI_OK;
}
