// SPDX-License-Identifier: BSD-2-Clause
// CDS 6.24-6.26: bounded, expiring capability deposit table.
#pragma once

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t reference;
    uint64_t expires;
    uint64_t cap;
} VcHeld;

typedef struct {
    uint32_t next;
    VcHeld *held;
    size_t len;
    size_t limit;
    uint64_t life;
} VcDeposits;

bool vc_deposits_init(VcDeposits *d, size_t limit, uint64_t life);
void vc_deposits_free(VcDeposits *d);
bool vc_deposits_put(VcDeposits *d, uint64_t cap, uint64_t now, uint32_t *out_ref);
bool vc_deposits_take(VcDeposits *d, uint32_t reference, uint64_t *out_cap);
size_t vc_deposits_expire(VcDeposits *d, uint64_t now);
