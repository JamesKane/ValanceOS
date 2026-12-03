// SPDX-License-Identifier: BSD-2-Clause
// Physical frame bump allocator.
#include "qk_core.h"

void qk_frames_init(QkFrames *f) {
    f->n = 0;
    f->taken = 0;
}

void qk_frames_add(QkFrames *f, uint64_t base, uint64_t len) {
    uint64_t start = base < QK_PAGE ? QK_PAGE : base;
    uint64_t next = (start + QK_PAGE - 1) & ~(QK_PAGE - 1);
    uint64_t end = (base + len) & ~(QK_PAGE - 1);
    if (next < end && f->n < QK_MAX_RUNS) {
        f->runs[f->n++] = (QkRun){ .next = next, .end = end };
    }
}

bool qk_frames_take(QkFrames *f, uint64_t *out_page) {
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

uint64_t qk_frames_left(const QkFrames *f) {
    uint64_t sum = 0;
    for (size_t i = 0; i < f->n; ++i) {
        sum += (f->runs[i].end - f->runs[i].next) / QK_PAGE;
    }
    return sum;
}
