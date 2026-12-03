// SPDX-License-Identifier: BSD-2-Clause
// Physical frame allocator: bump runs + O(1) in-page free list.
#include "qk_core.h"

void qk_frames_init(QkFrames *f) {
    f->n = 0;
    f->taken = 0;
    f->free_head = 0;
    f->free_count = 0;
}

void qk_frames_add(QkFrames *f, uint64_t base, uint64_t len) {
    uint64_t start = base < QK_PAGE ? QK_PAGE : base;
    uint64_t next = (start + QK_PAGE - 1) & ~(QK_PAGE - 1);
    uint64_t end = (base + len) & ~(QK_PAGE - 1);
    if (next < end && f->n < QK_MAX_RUNS) {
        f->runs[f->n++] = (QkRun){ .next = next, .end = end };
    }
}

bool qk_frames_take(QkFrames *f, const QkPhys *phys, uint64_t *out_page) {
    if (f->free_head != 0 && phys != nullptr) {
        uint64_t p = f->free_head;
        f->free_head = phys->read(phys->ctx, p, 0);
        --f->free_count;
        ++f->taken;
        *out_page = p;
        return true;
    }
    for (size_t i = 0; i < f->n; ++i) {
        if (f->runs[i].next < f->runs[i].end) {
            uint64_t p = f->runs[i].next;
            f->runs[i].next += QK_PAGE;
            ++f->taken;
            *out_page = p;
            return true;
        }
    }
    return false;
}

void qk_frames_put(QkFrames *f, const QkPhys *phys, uint64_t page) {
    if (page == 0 || (page % QK_PAGE) != 0 || phys == nullptr) return;
    phys->write(phys->ctx, page, 0, f->free_head);
    f->free_head = page;
    ++f->free_count;
    if (f->taken > 0) --f->taken;
}

uint64_t qk_frames_left(const QkFrames *f) {
    uint64_t sum = f->free_count;
    for (size_t i = 0; i < f->n; ++i) {
        sum += (f->runs[i].end - f->runs[i].next) / QK_PAGE;
    }
    return sum;
}
