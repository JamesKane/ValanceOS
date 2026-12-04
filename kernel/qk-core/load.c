// SPDX-License-Identifier: BSD-2-Clause
// Program loader into a domain's address space.
#include "qk_core.h"

static enum QkLoadErr map_err(enum QkMmuErr e) {
    switch (e) {
    case QK_MMU_OK: return QK_LOAD_OK;
    case QK_MMU_MEMORY: return QK_LOAD_MAP_MEMORY;
    case QK_MMU_TAKEN: return QK_LOAD_MAP_TAKEN;
    case QK_MMU_UNALIGNED: return QK_LOAD_MAP_UNALIGNED;
    case QK_MMU_OUT_OF_RANGE: return QK_LOAD_MAP_OUT_OF_RANGE;
    }
    return QK_LOAD_MAP_OUT_OF_RANGE;
}

enum QkLoadErr qk_load(const BiImage *image, uint64_t root, uint64_t floor,
                       const QkPhys *phys, QkFrames *frames, QkStart *out_start) {
    uint64_t sp = floor;
    // The stack and its guard page must fit under the floor, or the sums below wrap.
    if (image->stack > floor || floor - image->stack < QK_PAGE) return QK_LOAD_OVER_KERNEL;
    uint64_t stack_base = sp - image->stack;
    for (size_t i = 0; i < image->count; ++i) {
        BiSegment s = bi_image_segment(image, i);
        uint64_t end = (s.va + s.mem_len + QK_PAGE - 1) & ~(QK_PAGE - 1);
        if (end > stack_base - QK_PAGE) return QK_LOAD_OVER_KERNEL;
        enum QkAccess access = (s.flags & BI_EXEC)    ? QK_ACCESS_USER_RX
                               : (s.flags & BI_WRITE) ? QK_ACCESS_USER_RW
                                                      : QK_ACCESS_USER_RO;
        size_t dlen = 0;
        const uint8_t *data = bi_image_payload(image, &s, &dlen);
        for (uint64_t va = s.va; va < end; va += QK_PAGE) {
            uint64_t page = 0;
            if (!qk_frames_take(frames, phys, &page)) return QK_LOAD_MAP_MEMORY;
            phys->zero(phys->ctx, page);
            size_t at = (size_t)(va - s.va);
            if (at < dlen) {
                size_t n = dlen - at;
                if (n > QK_PAGE) n = QK_PAGE;
                phys->put(phys->ctx, page, data + at, n);
            }
            if (access == QK_ACCESS_USER_RX) phys->sync_code(phys->ctx, page);
            enum QkMmuErr err = qk_mmu_map_owned(root, va, page, access, phys, frames);
            if (err != QK_MMU_OK) {
                qk_frames_put(frames, phys, page);
                return map_err(err);
            }
        }
    }
    for (uint64_t va = stack_base; va < sp; va += QK_PAGE) {
        uint64_t page = 0;
        if (!qk_frames_take(frames, phys, &page)) return QK_LOAD_MAP_MEMORY;
        phys->zero(phys->ctx, page);
        enum QkMmuErr err = qk_mmu_map_owned(root, va, page, QK_ACCESS_USER_RW, phys, frames);
        if (err != QK_MMU_OK) {
            qk_frames_put(frames, phys, page);
            return map_err(err);
        }
    }
    if (out_start) *out_start = (QkStart){ .pc = image->entry, .sp = sp };
    return QK_LOAD_OK;
}
