// SPDX-License-Identifier: BSD-2-Clause
// Round-robin scheduler queue.
#include "qk_core.h"

bool qk_sched_slice(uint64_t hz, uint64_t *out_ticks) {
    if (hz < QK_SLICES_A_SECOND) return false;
    *out_ticks = hz / QK_SLICES_A_SECOND;
    return true;
}

void qk_queue_init(QkQueue *q, size_t cap) {
    q->cap = cap > QK_QUEUE_MAX ? QK_QUEUE_MAX : cap;
    q->head = 0;
    q->len = 0;
}

bool qk_queue_add(QkQueue *q, size_t id) {
    if (q->len == q->cap) return false;
    for (size_t i = 0; i < q->len; ++i) {
        if (q->ids[(q->head + i) % q->cap] == id) return false;
    }
    q->ids[(q->head + q->len) % q->cap] = id;
    ++q->len;
    return true;
}

bool qk_queue_next(QkQueue *q, size_t *out_id) {
    if (q->len == 0) return false;
    *out_id = q->ids[q->head];
    q->head = (q->head + 1) % q->cap;
    --q->len;
    return true;
}
