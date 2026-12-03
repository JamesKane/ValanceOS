// SPDX-License-Identifier: BSD-2-Clause
// Bounded timers with leeway and coalescing (C.14).
#pragma once

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint64_t at;
    uint64_t latest;
    uint64_t key;
    uint64_t id;
} VcTimerEntry;

typedef struct {
    VcTimerEntry *list;
    size_t len;
    size_t cap;
    uint64_t next_id;
} VcTimers;

bool vc_timers_init(VcTimers *t, size_t cap);
void vc_timers_free(VcTimers *t);
bool vc_timers_set(VcTimers *t, uint64_t at, uint64_t leeway, uint64_t key, uint64_t *out_id);
bool vc_timers_cancel(VcTimers *t, uint64_t id);
size_t vc_timers_due(const VcTimers *t, uint64_t now);
bool vc_timers_take(VcTimers *t, uint64_t now, uint64_t *out_key);
bool vc_timers_wake_by(const VcTimers *t, uint64_t *out_at);
