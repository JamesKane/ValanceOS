// SPDX-License-Identifier: BSD-2-Clause
// Bounded, expiring capability deposit table.
#include "deposits.h"
#include <stdlib.h>

bool vc_deposits_init(VcDeposits *d, size_t limit, uint64_t life) {
    *d = (VcDeposits){ .next = 1, .limit = limit, .life = life };
    if (limit > 0) {
        d->held = calloc(limit, sizeof(VcHeld));
        if (!d->held) {
            *d = (VcDeposits){};
            return false;
        }
    }
    return true;
}

void vc_deposits_free(VcDeposits *d) {
    free(d->held);
    *d = (VcDeposits){};
}

bool vc_deposits_put(VcDeposits *d, uint64_t cap, uint64_t now, uint32_t *out_ref) {
    if (d->len >= d->limit) return false;
    uint32_t ref = d->next;
    d->next = (d->next == UINT32_MAX) ? 1u : (d->next + 1u);
    uint64_t exp = (now > UINT64_MAX - d->life) ? UINT64_MAX : (now + d->life);
    d->held[d->len++] = (VcHeld){ .reference = ref, .expires = exp, .cap = cap };
    if (out_ref) *out_ref = ref;
    return true;
}

bool vc_deposits_take(VcDeposits *d, uint32_t reference, uint64_t *out_cap) {
    for (size_t i = 0; i < d->len; ++i) {
        if (d->held[i].reference == reference) {
            if (out_cap) *out_cap = d->held[i].cap;
            d->held[i] = d->held[--d->len];
            return true;
        }
    }
    return false;
}

size_t vc_deposits_expire(VcDeposits *d, uint64_t now) {
    size_t before = d->len;
    size_t w = 0;
    for (size_t r = 0; r < d->len; ++r) {
        if (d->held[r].expires > now) {
            d->held[w++] = d->held[r];
        }
    }
    d->len = w;
    return before - w;
}
