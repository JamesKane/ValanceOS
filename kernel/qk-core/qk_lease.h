// SPDX-License-Identifier: BSD-2-Clause
// Lease revocation core: leases, windows, streams, foreign peers, memory, and loans.
// Freestanding C23 (port of experiments/lease/src/lib.rs).
#pragma once

#include <stddef.h>
#include <stdint.h>

static constexpr size_t QK_MAX_LEASES = 32;
static constexpr size_t QK_MAX_WINDOWS = 16;
static constexpr size_t QK_MAX_STREAMS = 16;
static constexpr size_t QK_MAX_PEERS = 8;
static constexpr size_t QK_MAX_MEMS = 16;
static constexpr size_t QK_LEASE_PARENTS = 4;

static constexpr uint8_t QK_NO_LEASE = 0xffu;
static constexpr uint16_t QK_DOM_KERNEL = 0xfffeu;
static constexpr uint16_t QK_DOM_NONE = 0xffffu;

enum QkLeaseState : uint8_t {
    QK_LS_FREE = 0,
    QK_LS_HELD,
    QK_LS_QUIESCING,
    QK_LS_SEVERING,
    QK_LS_PINNED,
    QK_LS_CLEAR,
    QK_LS_ENDED,
};

enum QkDepState : uint8_t {
    QK_DEP_NONE = 0,
    QK_DEP_LIVE,
    QK_DEP_STOPPING,
    QK_DEP_LOOSE,
    QK_DEP_GONE,
};

enum QkLeaseErr : uint8_t {
    QK_LE_OK = 0,
    QK_LE_NOT_HELD,
    QK_LE_NOT_PROVIDER,
    QK_LE_BUSY,
    QK_LE_DEAD,
    QK_LE_EXHAUSTED,
};

#ifdef QK_CHECK_FLAWS
enum QkLeaseFlaw : uint8_t {
    QK_LFLAW_NONE = 0,
    QK_LFLAW_NO_TLB_WAIT,
    QK_LFLAW_NO_DRAIN_WAIT,
    QK_LFLAW_MINT_WHILE_ENDING,
    QK_LFLAW_NO_CASCADE,
    QK_LFLAW_CLEAR_BEFORE_CHILDREN,
    QK_LFLAW_FREE_WHILE_LENT,
    QK_LFLAW_DEATH_KEEPS_DEPENDENTS,
    QK_LFLAW_RELEASE_TRUSTS_HOLDER,
    QK_LFLAW_NO_DEADLINE,
    QK_LFLAW_LEND_TO_DEAD_STREAM,
    QK_LFLAW_FORCE_PEER,
    QK_LFLAW_WAIT_FOR_UNCONFINED,
    QK_LFLAW_PARENT_IGNORES_PIN,
    QK_LFLAW_SECOND_LEND_REPLACES,
    QK_LFLAW_COLLECT_ALL_MEMBERS,
    QK_LFLAW_FREE_ON_ANY_DEATH,
    QK_LFLAW_PROVIDER_BLOCKS,
};
#endif

typedef struct {
    void *ctx;
    void (*map)(void *ctx, uint8_t w);
    void (*unmap)(void *ctx, uint8_t w);
    bool (*tlb_clean)(void *ctx, uint8_t w);
    void (*stream_enable)(void *ctx, uint8_t s);
    void (*stream_abort)(void *ctx, uint8_t s);
    bool (*stream_drained)(void *ctx, uint8_t s);
    void (*peer_stop)(void *ctx, uint8_t p);
    bool (*peer_stopped)(void *ctx, uint8_t p);
    void (*iommu_map)(void *ctx, uint8_t s, uint8_t m);
    void (*iommu_unmap)(void *ctx, uint8_t s, uint8_t m);
    void (*free_mem)(void *ctx, uint8_t m);
} QkLeaseHal;

typedef struct {
    enum QkLeaseState state;
    uint8_t parents[QK_LEASE_PARENTS]; // QK_NO_LEASE = none
    uint16_t provider;                 // QK_DOM_NONE = bundle / dead provider
    uint16_t holder;                   // QK_DOM_KERNEL or domain id
    bool forced;
} QkLease;

typedef struct {
    enum QkDepState state;
    uint8_t lease;
} QkDep;

typedef struct {
    bool live;
    uint64_t holders; // bitmask of domain ids
    uint32_t lent;    // bitmask of stream indices
} QkMem;

typedef struct {
    QkLease leases[QK_MAX_LEASES];
    QkDep windows[QK_MAX_WINDOWS];
    QkDep streams[QK_MAX_STREAMS];
    bool unconfined[QK_MAX_STREAMS];
    QkDep peers[QK_MAX_PEERS];
    QkMem mems[QK_MAX_MEMS];
#ifdef QK_CHECK_FLAWS
    enum QkLeaseFlaw flaw;
#endif
} QkLeaseGraph;

void qk_lease_init(QkLeaseGraph *g);

enum QkLeaseErr qk_lease_mint(QkLeaseGraph *g, uint8_t slot, uint16_t provider, uint16_t holder,
                              const uint8_t parents[QK_LEASE_PARENTS]);
enum QkLeaseErr qk_lease_mint_window(QkLeaseGraph *g, uint8_t w, uint8_t l, const QkLeaseHal *hal);
enum QkLeaseErr qk_lease_mint_stream(QkLeaseGraph *g, uint8_t s, uint8_t l, const QkLeaseHal *hal);
void qk_lease_attach_peer(QkLeaseGraph *g, uint8_t p, uint8_t l);

enum QkLeaseErr qk_lease_lend(QkLeaseGraph *g, uint8_t s, uint8_t m, uint16_t by, const QkLeaseHal *hal);
enum QkLeaseErr qk_lease_share(QkLeaseGraph *g, uint8_t m, uint16_t by, uint16_t to);
enum QkLeaseErr qk_lease_close_mem(QkLeaseGraph *g, uint8_t m, uint16_t by);
enum QkLeaseErr qk_lease_retire(QkLeaseGraph *g, uint8_t s, uint8_t m, const QkLeaseHal *hal);

enum QkLeaseErr qk_lease_end(QkLeaseGraph *g, uint8_t l, uint16_t by);
enum QkLeaseErr qk_lease_release(QkLeaseGraph *g, uint8_t l, uint16_t by);
void qk_lease_expire(QkLeaseGraph *g, uint8_t l);
void qk_lease_domain_died(QkLeaseGraph *g, uint16_t d);
enum QkLeaseErr qk_lease_provider_done(QkLeaseGraph *g, uint8_t l, uint16_t by, bool reset, const QkLeaseHal *hal);

bool qk_lease_advance(QkLeaseGraph *g, const QkLeaseHal *hal);
