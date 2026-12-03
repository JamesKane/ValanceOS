// SPDX-License-Identifier: BSD-2-Clause
// Lease revocation core implementation. Freestanding C23.
#include "qk_lease.h"

#ifdef QK_CHECK_FLAWS
#define LFLAW(g, f) ((g)->flaw == (f))
#else
#define LFLAW(g, f) (false)
#endif

static inline uint64_t dom_bit(uint16_t d) {
    return (d < 64u) ? (1ULL << d) : 0ULL;
}

void qk_lease_init(QkLeaseGraph *g) {
    *g = (QkLeaseGraph){};
    for (size_t i = 0; i < QK_MAX_LEASES; ++i) {
        g->leases[i].provider = QK_DOM_NONE;
        g->leases[i].holder = QK_DOM_KERNEL;
        for (size_t p = 0; p < QK_LEASE_PARENTS; ++p) g->leases[i].parents[p] = QK_NO_LEASE;
    }
}

static bool is_child(const QkLeaseGraph *g, size_t c, uint8_t l) {
    if (g->leases[c].state == QK_LS_FREE) return false;
    for (size_t p = 0; p < QK_LEASE_PARENTS; ++p) {
        if (g->leases[c].parents[p] == l) return true;
    }
    return false;
}

static bool can_derive(const QkLeaseGraph *g, uint8_t l) {
    if (l >= QK_MAX_LEASES) return false;
    switch (g->leases[l].state) {
    case QK_LS_HELD:
        return true;
    case QK_LS_QUIESCING:
    case QK_LS_SEVERING:
    case QK_LS_PINNED:
    case QK_LS_CLEAR:
    case QK_LS_ENDED:
        return LFLAW(g, QK_LFLAW_MINT_WHILE_ENDING);
    case QK_LS_FREE:
        return false;
    }
    return false;
}

enum QkLeaseErr qk_lease_mint(QkLeaseGraph *g, uint8_t slot, uint16_t provider, uint16_t holder,
                              const uint8_t parents[QK_LEASE_PARENTS]) {
    if (slot >= QK_MAX_LEASES || g->leases[slot].state != QK_LS_FREE) return QK_LE_EXHAUSTED;
    for (size_t p = 0; p < QK_LEASE_PARENTS; ++p) {
        if (parents && parents[p] != QK_NO_LEASE && !can_derive(g, parents[p])) return QK_LE_NOT_HELD;
    }
    QkLease *x = &g->leases[slot];
    x->state = QK_LS_HELD;
    x->provider = provider;
    x->holder = holder;
    x->forced = false;
    for (size_t p = 0; p < QK_LEASE_PARENTS; ++p) {
        x->parents[p] = parents ? parents[p] : QK_NO_LEASE;
    }
    return QK_LE_OK;
}

enum QkLeaseErr qk_lease_mint_window(QkLeaseGraph *g, uint8_t w, uint8_t l, const QkLeaseHal *hal) {
    if (w >= QK_MAX_WINDOWS || g->windows[w].state != QK_DEP_NONE) return QK_LE_EXHAUSTED;
    if (!can_derive(g, l)) return QK_LE_NOT_HELD;
    g->windows[w] = (QkDep){ .state = QK_DEP_LIVE, .lease = l };
    if (hal && hal->map) hal->map(hal->ctx, w);
    return QK_LE_OK;
}

enum QkLeaseErr qk_lease_mint_stream(QkLeaseGraph *g, uint8_t s, uint8_t l, const QkLeaseHal *hal) {
    if (s >= QK_MAX_STREAMS) return QK_LE_EXHAUSTED;
    if (g->streams[s].state != QK_DEP_NONE && g->streams[s].state != QK_DEP_GONE) return QK_LE_EXHAUSTED;
    if (!can_derive(g, l)) return QK_LE_NOT_HELD;
    g->streams[s] = (QkDep){ .state = QK_DEP_LIVE, .lease = l };
    if (hal && hal->stream_enable) hal->stream_enable(hal->ctx, s);
    return QK_LE_OK;
}

void qk_lease_attach_peer(QkLeaseGraph *g, uint8_t p, uint8_t l) {
    if (p < QK_MAX_PEERS) g->peers[p] = (QkDep){ .state = QK_DEP_LIVE, .lease = l };
}

enum QkLeaseErr qk_lease_lend(QkLeaseGraph *g, uint8_t s, uint8_t m, uint16_t by, const QkLeaseHal *hal) {
    if (s >= QK_MAX_STREAMS || m >= QK_MAX_MEMS) return QK_LE_DEAD;
    if (g->streams[s].state != QK_DEP_LIVE && !LFLAW(g, QK_LFLAW_LEND_TO_DEAD_STREAM)) return QK_LE_DEAD;
    QkMem *mem = &g->mems[m];
    if (!mem->live || (mem->holders & dom_bit(by)) == 0 || (mem->lent & (1u << s)) != 0) return QK_LE_BUSY;
    if (LFLAW(g, QK_LFLAW_SECOND_LEND_REPLACES)) mem->lent = (1u << s);
    else mem->lent |= (1u << s);
    if (hal && hal->iommu_map) hal->iommu_map(hal->ctx, s, m);
    return QK_LE_OK;
}

enum QkLeaseErr qk_lease_share(QkLeaseGraph *g, uint8_t m, uint16_t by, uint16_t to) {
    if (m >= QK_MAX_MEMS || (g->mems[m].holders & dom_bit(by)) == 0) return QK_LE_BUSY;
    g->mems[m].holders |= dom_bit(to);
    return QK_LE_OK;
}

enum QkLeaseErr qk_lease_close_mem(QkLeaseGraph *g, uint8_t m, uint16_t by) {
    if (m >= QK_MAX_MEMS || (g->mems[m].holders & dom_bit(by)) == 0) return QK_LE_BUSY;
    g->mems[m].holders &= ~dom_bit(by);
    return QK_LE_OK;
}

enum QkLeaseErr qk_lease_retire(QkLeaseGraph *g, uint8_t s, uint8_t m, const QkLeaseHal *hal) {
    if (s >= QK_MAX_STREAMS || m >= QK_MAX_MEMS) return QK_LE_BUSY;
    if ((g->mems[m].lent & (1u << s)) == 0) return QK_LE_BUSY;
    if (g->streams[s].state != QK_DEP_LIVE) return QK_LE_DEAD;
    if (hal && hal->iommu_unmap) hal->iommu_unmap(hal->ctx, s, m);
    g->mems[m].lent &= ~(1u << s);
    return QK_LE_OK;
}

static void begin_quiesce(QkLeaseGraph *g, uint8_t l) {
    if (g->leases[l].state == QK_LS_HELD) g->leases[l].state = QK_LS_QUIESCING;
    if (LFLAW(g, QK_LFLAW_NO_CASCADE)) return;
    for (size_t c = 0; c < QK_MAX_LEASES; ++c) {
        if (is_child(g, c, l) && g->leases[c].state == QK_LS_HELD) begin_quiesce(g, (uint8_t)c);
    }
}

enum QkLeaseErr qk_lease_end(QkLeaseGraph *g, uint8_t l, uint16_t by) {
    if (l >= QK_MAX_LEASES) return QK_LE_NOT_HELD;
    if (g->leases[l].provider != by) return QK_LE_NOT_PROVIDER;
    if (g->leases[l].state != QK_LS_HELD) return QK_LE_NOT_HELD;
    begin_quiesce(g, l);
    return QK_LE_OK;
}

enum QkLeaseErr qk_lease_release(QkLeaseGraph *g, uint8_t l, uint16_t by) {
    if (l >= QK_MAX_LEASES) return QK_LE_NOT_HELD;
    if (g->leases[l].holder != by) return QK_LE_NOT_PROVIDER;
    if (g->leases[l].state != QK_LS_HELD && g->leases[l].state != QK_LS_QUIESCING) return QK_LE_NOT_HELD;
    begin_quiesce(g, l);
    if (LFLAW(g, QK_LFLAW_RELEASE_TRUSTS_HOLDER)) {
        for (size_t w = 0; w < QK_MAX_WINDOWS; ++w) {
            if (g->windows[w].lease == l && g->windows[w].state == QK_DEP_LIVE) g->windows[w].state = QK_DEP_GONE;
        }
    }
    g->leases[l].state = QK_LS_SEVERING;
    return QK_LE_OK;
}

static void sever_lease(QkLeaseGraph *g, uint8_t l) {
    switch (g->leases[l].state) {
    case QK_LS_HELD:
    case QK_LS_QUIESCING:
        g->leases[l].state = QK_LS_SEVERING;
        break;
    case QK_LS_CLEAR:
        if (!LFLAW(g, QK_LFLAW_PROVIDER_BLOCKS)) g->leases[l].state = QK_LS_ENDED;
        break;
    case QK_LS_FREE:
    case QK_LS_SEVERING:
    case QK_LS_PINNED:
    case QK_LS_ENDED:
        break;
    }
    g->leases[l].forced = (g->leases[l].state == QK_LS_SEVERING || g->leases[l].state == QK_LS_PINNED);
    for (size_t c = 0; c < QK_MAX_LEASES; ++c) {
        if (is_child(g, c, l) && g->leases[c].state != QK_LS_ENDED && g->leases[c].state != QK_LS_FREE) {
            sever_lease(g, (uint8_t)c);
        }
    }
}

void qk_lease_expire(QkLeaseGraph *g, uint8_t l) {
    if (l >= QK_MAX_LEASES || LFLAW(g, QK_LFLAW_NO_DEADLINE)) return;
    enum QkLeaseState st = g->leases[l].state;
    if (st == QK_LS_QUIESCING || st == QK_LS_SEVERING || st == QK_LS_PINNED || st == QK_LS_CLEAR) {
        sever_lease(g, l);
    }
}

void qk_lease_domain_died(QkLeaseGraph *g, uint16_t d) {
    for (size_t l = 0; l < QK_MAX_LEASES; ++l) {
        if (g->leases[l].state == QK_LS_FREE) continue;
        if (g->leases[l].provider == d) {
            g->leases[l].provider = QK_DOM_NONE;
            if (g->leases[l].state == QK_LS_CLEAR) g->leases[l].state = QK_LS_ENDED;
        }
        if (g->leases[l].holder == d &&
            (g->leases[l].state == QK_LS_HELD || g->leases[l].state == QK_LS_QUIESCING) &&
            !LFLAW(g, QK_LFLAW_DEATH_KEEPS_DEPENDENTS)) {
            begin_quiesce(g, (uint8_t)l);
            g->leases[l].state = QK_LS_SEVERING;
        }
    }
    uint64_t b = dom_bit(d);
    for (size_t m = 0; m < QK_MAX_MEMS; ++m) {
        if (LFLAW(g, QK_LFLAW_FREE_ON_ANY_DEATH) && (g->mems[m].holders & b) != 0) g->mems[m].holders = 0;
        g->mems[m].holders &= ~b;
    }
}

static bool is_under(const QkLeaseGraph *g, uint8_t l, uint8_t ancestor) {
    if (l == ancestor) return true;
    for (size_t p = 0; p < QK_LEASE_PARENTS; ++p) {
        uint8_t par = g->leases[l].parents[p];
        if (par != QK_NO_LEASE && is_under(g, par, ancestor)) return true;
    }
    return false;
}

static void collect_loans(QkLeaseGraph *g, uint8_t s, const QkLeaseHal *hal) {
    for (size_t m = 0; m < QK_MAX_MEMS; ++m) {
        if ((g->mems[m].lent & (1u << s)) != 0) {
            if (hal && hal->iommu_unmap) hal->iommu_unmap(hal->ctx, s, (uint8_t)m);
            if (LFLAW(g, QK_LFLAW_COLLECT_ALL_MEMBERS)) g->mems[m].lent = 0;
            g->mems[m].lent &= ~(1u << s);
        }
    }
}

enum QkLeaseErr qk_lease_provider_done(QkLeaseGraph *g, uint8_t l, uint16_t by, bool reset, const QkLeaseHal *hal) {
    if (l >= QK_MAX_LEASES) return QK_LE_NOT_HELD;
    if (g->leases[l].provider != by) return QK_LE_NOT_PROVIDER;
    if (g->leases[l].state != QK_LS_CLEAR) return QK_LE_NOT_HELD;
    g->leases[l].state = QK_LS_ENDED;
    if (reset) {
        for (size_t s = 0; s < QK_MAX_STREAMS; ++s) {
            if (g->streams[s].state == QK_DEP_LOOSE && is_under(g, g->streams[s].lease, l)) {
                collect_loans(g, (uint8_t)s, hal);
                g->streams[s].state = QK_DEP_GONE;
            }
        }
    }
    return QK_LE_OK;
}

static bool children_ended(const QkLeaseGraph *g, uint8_t l) {
    for (size_t c = 0; c < QK_MAX_LEASES; ++c) {
        if (is_child(g, c, l) && g->leases[c].state != QK_LS_ENDED) return false;
    }
    return true;
}

static bool child_pinned(const QkLeaseGraph *g, uint8_t l) {
    bool any_pin = false;
    for (size_t c = 0; c < QK_MAX_LEASES; ++c) {
        if (!is_child(g, c, l)) continue;
        if (g->leases[c].state == QK_LS_PINNED) any_pin = true;
        else if (g->leases[c].state != QK_LS_ENDED) return false;
    }
    return any_pin;
}

static bool sever_one(QkLeaseGraph *g, uint8_t l, const QkLeaseHal *hal) {
    for (size_t w = 0; w < QK_MAX_WINDOWS; ++w) {
        if (g->windows[w].lease != l) continue;
        if (g->windows[w].state == QK_DEP_LIVE) {
            if (hal && hal->unmap) hal->unmap(hal->ctx, (uint8_t)w);
            g->windows[w].state = LFLAW(g, QK_LFLAW_NO_TLB_WAIT) ? QK_DEP_GONE : QK_DEP_STOPPING;
            return true;
        }
        if (g->windows[w].state == QK_DEP_STOPPING && (!hal || !hal->tlb_clean || hal->tlb_clean(hal->ctx, (uint8_t)w))) {
            g->windows[w].state = QK_DEP_GONE;
            return true;
        }
    }
    for (size_t s = 0; s < QK_MAX_STREAMS; ++s) {
        if (g->streams[s].lease != l) continue;
        if (g->streams[s].state == QK_DEP_LIVE) {
            if (g->unconfined[s] && !LFLAW(g, QK_LFLAW_WAIT_FOR_UNCONFINED)) {
                g->streams[s].state = QK_DEP_LOOSE;
                return true;
            }
            if (hal && hal->stream_abort) hal->stream_abort(hal->ctx, (uint8_t)s);
            g->streams[s].state = QK_DEP_STOPPING;
            return true;
        }
        if (g->streams[s].state == QK_DEP_STOPPING &&
            (LFLAW(g, QK_LFLAW_NO_DRAIN_WAIT) || !hal || !hal->stream_drained || hal->stream_drained(hal->ctx, (uint8_t)s))) {
            collect_loans(g, (uint8_t)s, hal);
            g->streams[s].state = QK_DEP_GONE;
            return true;
        }
    }
    for (size_t p = 0; p < QK_MAX_PEERS; ++p) {
        if (g->peers[p].lease != l) continue;
        if (g->peers[p].state == QK_DEP_LIVE) {
            if (hal && hal->peer_stop) hal->peer_stop(hal->ctx, (uint8_t)p);
            g->peers[p].state = QK_DEP_STOPPING;
            return true;
        }
        if (g->peers[p].state == QK_DEP_STOPPING &&
            ((hal && hal->peer_stopped && hal->peer_stopped(hal->ctx, (uint8_t)p)) ||
             (LFLAW(g, QK_LFLAW_FORCE_PEER) && g->leases[l].forced))) {
            g->peers[p].state = QK_DEP_GONE;
            return true;
        }
    }

    for (size_t w = 0; w < QK_MAX_WINDOWS; ++w) {
        if (g->windows[w].lease == l &&
            g->windows[w].state != QK_DEP_NONE && g->windows[w].state != QK_DEP_GONE && g->windows[w].state != QK_DEP_LOOSE) {
            return false;
        }
    }
    for (size_t s = 0; s < QK_MAX_STREAMS; ++s) {
        if (g->streams[s].lease == l &&
            g->streams[s].state != QK_DEP_NONE && g->streams[s].state != QK_DEP_GONE && g->streams[s].state != QK_DEP_LOOSE) {
            return false;
        }
    }
    bool waiting = false;
    for (size_t p = 0; p < QK_MAX_PEERS; ++p) {
        if (g->peers[p].lease == l && g->peers[p].state == QK_DEP_STOPPING) waiting = true;
    }
    if (g->leases[l].forced && (waiting || child_pinned(g, l))) {
        if (LFLAW(g, QK_LFLAW_PARENT_IGNORES_PIN) && !waiting) {
            g->leases[l].state = QK_LS_CLEAR;
            return true;
        }
        g->leases[l].state = QK_LS_PINNED;
        return true;
    }
    if (!waiting && (LFLAW(g, QK_LFLAW_CLEAR_BEFORE_CHILDREN) || children_ended(g, l))) {
        g->leases[l].state = (g->leases[l].provider != QK_DOM_NONE) ? QK_LS_CLEAR : QK_LS_ENDED;
        g->leases[l].forced = false;
        return true;
    }
    return false;
}

static bool unpin_lease(QkLeaseGraph *g, uint8_t l, const QkLeaseHal *hal) {
    for (size_t p = 0; p < QK_MAX_PEERS; ++p) {
        if (g->peers[p].lease == l && g->peers[p].state == QK_DEP_STOPPING &&
            hal && hal->peer_stopped && hal->peer_stopped(hal->ctx, (uint8_t)p)) {
            g->peers[p].state = QK_DEP_GONE;
            return true;
        }
    }
    bool waiting = false;
    for (size_t p = 0; p < QK_MAX_PEERS; ++p) {
        if (g->peers[p].lease == l && g->peers[p].state == QK_DEP_STOPPING) waiting = true;
    }
    if (!waiting && children_ended(g, l)) {
        g->leases[l].state = QK_LS_SEVERING;
        g->leases[l].forced = false;
        return true;
    }
    return false;
}

bool qk_lease_advance(QkLeaseGraph *g, const QkLeaseHal *hal) {
    for (size_t l = 0; l < QK_MAX_LEASES; ++l) {
        if (g->leases[l].state == QK_LS_QUIESCING && g->leases[l].holder == QK_DOM_KERNEL && children_ended(g, (uint8_t)l)) {
            g->leases[l].state = QK_LS_SEVERING;
            return true;
        }
    }
    for (size_t l = 0; l < QK_MAX_LEASES; ++l) {
        if (g->leases[l].state == QK_LS_SEVERING && sever_one(g, (uint8_t)l, hal)) return true;
        if (g->leases[l].state == QK_LS_PINNED && unpin_lease(g, (uint8_t)l, hal)) return true;
    }
    for (size_t m = 0; m < QK_MAX_MEMS; ++m) {
        bool lent_ok = LFLAW(g, QK_LFLAW_FREE_WHILE_LENT) || g->mems[m].lent == 0;
        if (g->mems[m].live && g->mems[m].holders == 0 && lent_ok) {
            if (hal && hal->free_mem) hal->free_mem(hal->ctx, (uint8_t)m);
            g->mems[m] = (QkMem){};
            return true;
        }
    }
    return false;
}
