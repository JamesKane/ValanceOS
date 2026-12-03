// SPDX-License-Identifier: BSD-2-Clause
// Bounded timers with leeway and coalescing (C.14).
#include "timers.h"
#include <stdlib.h>

bool vc_timers_init(VcTimers *t, size_t cap) {
    *t = (VcTimers){ .cap = cap };
    if (cap > 0) {
        t->list = calloc(cap, sizeof(VcTimerEntry));
        if (!t->list) {
            *t = (VcTimers){};
            return false;
        }
    }
    return true;
}

void vc_timers_free(VcTimers *t) {
    free(t->list);
    *t = (VcTimers){};
}

bool vc_timers_set(VcTimers *t, uint64_t at, uint64_t leeway, uint64_t key, uint64_t *out_id) {
    if (t->len >= t->cap) return false;
    uint64_t id = t->next_id++;
    // Sorted descending by `at` (soonest last). Equal deadlines fire in FIFO order.
    size_t pos = 0;
    while (pos < t->len && t->list[pos].at > at) ++pos;
    for (size_t i = t->len; i > pos; --i) t->list[i] = t->list[i - 1];
    uint64_t latest = (at > UINT64_MAX - leeway) ? UINT64_MAX : (at + leeway);
    t->list[pos] = (VcTimerEntry){ .at = at, .latest = latest, .key = key, .id = id };
    ++t->len;
    if (out_id) *out_id = id;
    return true;
}

bool vc_timers_cancel(VcTimers *t, uint64_t id) {
    for (size_t i = 0; i < t->len; ++i) {
        if (t->list[i].id == id) {
            for (size_t j = i; j + 1 < t->len; ++j) t->list[j] = t->list[j + 1];
            --t->len;
            return true;
        }
    }
    return false;
}

size_t vc_timers_due(const VcTimers *t, uint64_t now) {
    size_t pos = 0;
    while (pos < t->len && t->list[pos].at > now) ++pos;
    return t->len - pos;
}

bool vc_timers_take(VcTimers *t, uint64_t now, uint64_t *out_key) {
    if (t->len == 0 || t->list[t->len - 1].at > now) return false;
    if (out_key) *out_key = t->list[t->len - 1].key;
    --t->len;
    return true;
}

bool vc_timers_wake_by(const VcTimers *t, uint64_t *out_at) {
    if (t->len == 0) return false;
    uint64_t best = t->list[0].latest;
    for (size_t i = 1; i < t->len; ++i) {
        if (t->list[i].latest < best) best = t->list[i].latest;
    }
    if (out_at) *out_at = best;
    return true;
}
