// SPDX-License-Identifier: BSD-2-Clause
// Tagged-union object arena, synchronous capability IPC, Signals, and WaitSets.
// Freestanding C23.
#include "qk_ipc.h"

#ifdef QK_CHECK_FLAWS
#define IFLAW(ipc, f) ((ipc)->flaw == (f))
#else
#define IFLAW(ipc, f) (false)
#endif

void qk_ipc_init(QkIpc *ipc, QkDomainTable *doms, size_t max_objs, size_t max_slots) {
    if (max_objs > QK_MAX_OBJECTS) max_objs = QK_MAX_OBJECTS;
    if (max_slots > QK_MAX_SLOTS) max_slots = QK_MAX_SLOTS;
    *ipc = (QkIpc){ .doms = doms, .cap_objs = max_objs, .cap_slots = max_slots };
    for (size_t i = 0; i < QK_MAX_DOMAINS; ++i) {
        ipc->thr_gift_slot[i] = QK_NO_GIFT;
        ipc->thr_waitset[i] = QK_NIL;
    }
}

bool qk_obj_alloc(QkIpc *ipc, enum QkObjKind kind, QkHandle *out) {
    for (size_t i = 0; i < ipc->cap_objs; ++i) {
        if (ipc->objs[i].kind == QK_OBJ_FREE) {
            uint16_t gen = (uint16_t)(ipc->objs[i].gen + 1u);
            ipc->objs[i] = (QkObject){ .kind = kind, .gen = gen };
            if (out) *out = (QkHandle){ .index = (uint16_t)i, .gen = gen };
            return true;
        }
    }
    return false;
}

QkObject *qk_obj_deref(QkIpc *ipc, QkHandle h) {
    if (h.index >= ipc->cap_objs) return nullptr;
    QkObject *o = &ipc->objs[h.index];
    if (o->kind == QK_OBJ_FREE || o->gen != h.gen) return nullptr;
    return o;
}

void qk_obj_free(QkIpc *ipc, QkHandle h) {
    QkObject *o = qk_obj_deref(ipc, h);
    if (!o) return;
    uint16_t gen = o->gen;
    *o = (QkObject){ .kind = QK_OBJ_FREE, .gen = gen };
}

static bool dom_alive(const QkIpc *ipc, uint16_t d) {
    return d < ipc->doms->cap_domains && ipc->doms->domains[d].life == QK_LIFE_ALIVE;
}

static bool find_free_slot(const QkIpc *ipc, uint16_t d, uint32_t *out_slot) {
    if (!dom_alive(ipc, d)) return false;
    const QkDomain *dom = &ipc->doms->domains[d];
    size_t free_cnt = 0;
    size_t first = ipc->cap_slots;
    for (size_t s = 1; s < ipc->cap_slots; ++s) {
        if (dom->caps[s].kind == QK_CAP_NONE) {
            ++free_cnt;
            if (first == ipc->cap_slots) first = s;
        }
    }
    if (free_cnt <= dom->reserved_slots || first == ipc->cap_slots) return false;
    if (out_slot) *out_slot = (uint32_t)first;
    return true;
}

static void ws_fire_member(QkIpc *ipc, QkHandle ws_h, QkWaitSetObj *ws, size_t m) {
    QkWsMember *mem = &ws->members[m];
    if (mem->queued && !IFLAW(ipc, QK_IFLAW_NO_COALESCE)) return;
    mem->queued = true;
    if (ws->ready_len < QK_WS_MAX_READY) {
        ws->ready[ws->ready_len++] = mem->key;
    }
    uint16_t owner = ws->owner_dom;
    if (owner < ipc->doms->cap_domains &&
        ipc->thr[owner] == QK_THR_PARKED &&
        qk_handle_eq(ipc->thr_waitset[owner], ws_h) &&
        !IFLAW(ipc, QK_IFLAW_NO_WAKE_ON_RAISE)) {
        ipc->thr[owner] = QK_THR_WOKEN;
    }
}

static void fire_source(QkIpc *ipc, enum QkWatchKind kind, QkHandle src) {
    for (size_t i = 0; i < ipc->cap_objs; ++i) {
        if (ipc->objs[i].kind != QK_OBJ_WAITSET) continue;
        QkWaitSetObj *ws = &ipc->objs[i].ws;
        for (size_t m = 0; m < QK_WS_MAX_MEMBERS; ++m) {
            if (ws->members[m].kind == kind && qk_handle_eq(ws->members[m].source, src)) {
                ws_fire_member(ipc, (QkHandle){ .index = (uint16_t)i, .gen = ipc->objs[i].gen }, ws, m);
            }
        }
    }
}

static bool ws_take(QkIpc *ipc, QkWaitSetObj *ws, uint64_t *out_key) {
    (void)ipc;
    if (ws->ready_len == 0) return false;
    uint64_t k = ws->ready[0];
    for (size_t i = 1; i < ws->ready_len; ++i) ws->ready[i - 1] = ws->ready[i];
    --ws->ready_len;
    if (!IFLAW(ipc, QK_IFLAW_QUEUED_STAYS_SET)) {
        for (size_t m = 0; m < QK_WS_MAX_MEMBERS; ++m) {
            if (ws->members[m].kind != QK_WATCH_NONE && ws->members[m].key == k) {
                ws->members[m].queued = false;
            }
        }
    }
    if (out_key) *out_key = k;
    return true;
}

static void lose_sender(QkIpc *ipc, QkHandle ep_h) {
    QkObject *o = qk_obj_deref(ipc, ep_h);
    if (!o || o->kind != QK_OBJ_ENDPOINT) return;
    if (o->ep.senders > 0) --o->ep.senders;
    if (o->ep.senders == 0 && !o->ep.noticed_no_senders) {
        o->ep.noticed_no_senders = true;
        fire_source(ipc, QK_WATCH_NO_SENDERS, ep_h);
    }
}

bool qk_ipc_new_endpoint(QkIpc *ipc, uint16_t server_dom, QkHandle *out_ep) {
    QkHandle h = QK_NIL;
    if (!qk_obj_alloc(ipc, QK_OBJ_ENDPOINT, &h)) return false;
    QkObject *o = qk_obj_deref(ipc, h);
    if (!o) return false;
    o->ep.server_dom = server_dom;
    if (out_ep) *out_ep = h;
    return true;
}

bool qk_ipc_new_signal(QkIpc *ipc, uint16_t owner_dom, QkHandle *out_sig) {
    QkHandle h = QK_NIL;
    if (!qk_obj_alloc(ipc, QK_OBJ_SIGNAL, &h)) return false;
    QkObject *o = qk_obj_deref(ipc, h);
    if (!o) return false;
    o->sig.owner_dom = owner_dom;
    if (out_sig) *out_sig = h;
    return true;
}

bool qk_ipc_new_waitset(QkIpc *ipc, uint16_t owner_dom, QkHandle *out_ws) {
    QkHandle h = QK_NIL;
    if (!qk_obj_alloc(ipc, QK_OBJ_WAITSET, &h)) return false;
    QkObject *o = qk_obj_deref(ipc, h);
    if (!o) return false;
    o->ws.owner_dom = owner_dom;
    if (out_ws) *out_ws = h;
    return true;
}

bool qk_ipc_grant_client(QkIpc *ipc, uint16_t dom, uint32_t slot, QkHandle ep, uint64_t badge) {
    QkObject *o = qk_obj_deref(ipc, ep);
    if (!o || o->kind != QK_OBJ_ENDPOINT) return false;
    QkCap cap = { .kind = QK_CAP_ENDPOINT_CLIENT, .target = ep, .badge = badge };
    if (!qk_domain_grant(ipc->doms, dom, slot, cap)) return false;
    ++o->ep.senders;
    return true;
}

bool qk_ipc_grant_server(QkIpc *ipc, uint16_t dom, uint32_t slot, QkHandle ep) {
    QkObject *o = qk_obj_deref(ipc, ep);
    if (!o || o->kind != QK_OBJ_ENDPOINT) return false;
    QkCap cap = { .kind = QK_CAP_ENDPOINT_SERVER, .target = ep };
    return qk_domain_grant(ipc->doms, dom, slot, cap);
}

enum QkIpcErr qk_ipc_call(QkIpc *ipc, uint16_t from, uint32_t ep_slot, uint64_t arg, uint32_t gift_slot) {
    if (!dom_alive(ipc, from) || ipc->thr[from] != QK_THR_IDLE) return QK_IPC_BUSY;
    if (ep_slot >= ipc->cap_slots) return QK_IPC_BAD_CAP;
    QkCap epc = ipc->doms->domains[from].caps[ep_slot];
    if (epc.kind != QK_CAP_ENDPOINT_CLIENT) return QK_IPC_BAD_CAP;
    QkObject *epo = qk_obj_deref(ipc, epc.target);
    if (!epo || epo->kind != QK_OBJ_ENDPOINT || epo->ep.server_gone || !dom_alive(ipc, epo->ep.server_dom)) return QK_IPC_GONE;

    bool has_gift = (gift_slot != QK_NO_GIFT);
    if (has_gift) {
        if (gift_slot >= ipc->cap_slots) return QK_IPC_NOTHING;
        QkCap gc = ipc->doms->domains[from].caps[gift_slot];
        if (gc.kind == QK_CAP_NONE) return QK_IPC_NOTHING;
        if (gc.in_flight) return QK_IPC_BUSY;
    }
    if (!IFLAW(ipc, QK_IFLAW_NO_RESERVE)) {
        if (!find_free_slot(ipc, from, nullptr)) return QK_IPC_FULL;
        ++ipc->doms->domains[from].reserved_slots;
    }

    QkCallMsg m = {
        .active = true,
        .from = from,
        .gen = ipc->doms->domains[from].generation,
        .arg = arg,
        .has_gift = has_gift,
        .gift_slot = gift_slot,
    };
    if (has_gift) {
#ifdef QK_CHECK_FLAWS
        if (IFLAW(ipc, QK_IFLAW_GIFT_TAKEN_AT_CALL)) {
            ipc->limbo = ipc->doms->domains[from].caps[gift_slot];
            ipc->has_limbo = true;
            ipc->doms->domains[from].caps[gift_slot] = (QkCap){};
            m.has_gift = false;
        } else
#endif
        {
            ipc->doms->domains[from].caps[gift_slot].in_flight = true;
            if (IFLAW(ipc, QK_IFLAW_IN_FLIGHT_NOT_COUNTED) &&
                ipc->doms->domains[from].caps[gift_slot].kind == QK_CAP_ENDPOINT_CLIENT) {
                lose_sender(ipc, ipc->doms->domains[from].caps[gift_slot].target);
            }
        }
    }

    ipc->thr[from] = QK_THR_CALLING;
    epo->ep.queue[from] = m;
    fire_source(ipc, QK_WATCH_ENDPOINT_CALL, epc.target);
    return QK_IPC_OK;
}

enum QkIpcErr qk_ipc_try_recv(QkIpc *ipc, uint16_t srv, uint32_t ep_slot,
                              uint16_t *out_from, uint64_t *out_arg, uint32_t *out_gift_slot) {
    if (out_gift_slot) *out_gift_slot = QK_NO_GIFT;
    if (!dom_alive(ipc, srv)) return QK_IPC_DEAD;
    if (ep_slot >= ipc->cap_slots) return QK_IPC_BAD_CAP;
    QkCap epc = ipc->doms->domains[srv].caps[ep_slot];
    if (epc.kind != QK_CAP_ENDPOINT_SERVER) return QK_IPC_BAD_CAP;
    QkObject *epo = qk_obj_deref(ipc, epc.target);
    if (!epo || epo->kind != QK_OBJ_ENDPOINT) return QK_IPC_BAD_CAP;
    if (epo->ep.active.active) return QK_IPC_BUSY;

    size_t idx = ipc->doms->cap_domains;
    for (size_t i = 0; i < ipc->doms->cap_domains; ++i) {
        if (epo->ep.queue[i].active) {
            idx = i;
            break;
        }
    }
    if (idx == ipc->doms->cap_domains) return QK_IPC_NOTHING;

    QkCallMsg m = epo->ep.queue[idx];
    uint32_t dst_slot = QK_NO_GIFT;
    if (m.has_gift) {
        QkCap held = ipc->doms->domains[idx].caps[m.gift_slot];
        held.in_flight = false;
        if (!find_free_slot(ipc, srv, &dst_slot)) {
            if (IFLAW(ipc, QK_IFLAW_FULL_TABLE_DROPS_GIFT)) {
                ipc->doms->domains[idx].caps[m.gift_slot] = (QkCap){};
                epo->ep.queue[idx].active = false;
                m.has_gift = false;
                epo->ep.active = m;
                if (held.kind == QK_CAP_ENDPOINT_CLIENT) lose_sender(ipc, held.target);
                if (out_from) *out_from = m.from;
                if (out_arg) *out_arg = m.arg;
                return QK_IPC_OK;
            }
            return QK_IPC_FULL;
        }
        ipc->doms->domains[srv].caps[dst_slot] = held;
        if (!IFLAW(ipc, QK_IFLAW_GIFT_COPIED)) {
            ipc->doms->domains[idx].caps[m.gift_slot] = (QkCap){};
        } else {
            ipc->doms->domains[idx].caps[m.gift_slot].in_flight = false;
        }
        if (IFLAW(ipc, QK_IFLAW_IN_FLIGHT_NOT_COUNTED) && held.kind == QK_CAP_ENDPOINT_CLIENT) {
            QkObject *t = qk_obj_deref(ipc, held.target);
            if (t && t->kind == QK_OBJ_ENDPOINT) ++t->ep.senders;
        }
        if (IFLAW(ipc, QK_IFLAW_GIFT_COPIED) && held.kind == QK_CAP_ENDPOINT_CLIENT) {
            QkObject *t = qk_obj_deref(ipc, held.target);
            if (t && t->kind == QK_OBJ_ENDPOINT) ++t->ep.senders;
        }
    }
#ifdef QK_CHECK_FLAWS
    else if (ipc->has_limbo) {
        if (!find_free_slot(ipc, srv, &dst_slot)) return QK_IPC_FULL;
        ipc->doms->domains[srv].caps[dst_slot] = ipc->limbo;
        ipc->has_limbo = false;
    }
#endif

    epo->ep.queue[idx].active = false;
    m.has_gift = false;
    epo->ep.active = m;
    if (out_from) *out_from = m.from;
    if (out_arg) *out_arg = m.arg;
    if (out_gift_slot) *out_gift_slot = dst_slot;
    return QK_IPC_OK;
}

static void fail_call(QkIpc *ipc, QkCallMsg m) {
    uint16_t to = m.from;
    if (!dom_alive(ipc, to) || ipc->doms->domains[to].generation != m.gen) return;
    if (m.has_gift) {
        QkCap *c = &ipc->doms->domains[to].caps[m.gift_slot];
        c->in_flight = false;
        if (IFLAW(ipc, QK_IFLAW_IN_FLIGHT_NOT_COUNTED) && c->kind == QK_CAP_ENDPOINT_CLIENT) {
            QkObject *t = qk_obj_deref(ipc, c->target);
            if (t && t->kind == QK_OBJ_ENDPOINT) ++t->ep.senders;
        }
    }
    if (!IFLAW(ipc, QK_IFLAW_NO_RESERVE) && ipc->doms->domains[to].reserved_slots > 0) {
        --ipc->doms->domains[to].reserved_slots;
    }
    ipc->thr[to] = QK_THR_ANSWERED_GONE;
    ipc->thr_val[to] = QK_REFUSED;
    ipc->thr_gift_slot[to] = QK_NO_GIFT;
}

// The server cap is gone: nobody can ever answer. Everyone waiting hears so, and
// later calls are refused.
static void end_endpoint(QkIpc *ipc, QkHandle ep_h) {
    QkObject *o = qk_obj_deref(ipc, ep_h);
    if (!o || o->kind != QK_OBJ_ENDPOINT) return;
    o->ep.server_gone = true;
    if (o->ep.active.active) {
        QkCallMsg m = o->ep.active;
        o->ep.active.active = false;
        fail_call(ipc, m);
    }
    for (size_t c = 0; c < ipc->doms->cap_domains; ++c) {
        if (o->ep.queue[c].active) {
            QkCallMsg m = o->ep.queue[c];
            o->ep.queue[c].active = false;
            fail_call(ipc, m);
        }
    }
}

enum QkIpcErr qk_ipc_reply(QkIpc *ipc, uint16_t srv, uint32_t ep_slot, uint64_t val, uint32_t gift_slot) {
    if (!dom_alive(ipc, srv)) return QK_IPC_DEAD;
    if (ep_slot >= ipc->cap_slots) return QK_IPC_BAD_CAP;
    QkCap epc = ipc->doms->domains[srv].caps[ep_slot];
    if (epc.kind != QK_CAP_ENDPOINT_SERVER) return QK_IPC_BAD_CAP;
    QkObject *epo = qk_obj_deref(ipc, epc.target);
    if (!epo || epo->kind != QK_OBJ_ENDPOINT || !epo->ep.active.active) return QK_IPC_NOTHING;

    bool has_gift = (gift_slot != QK_NO_GIFT);
    if (has_gift) {
        if (gift_slot >= ipc->cap_slots) return QK_IPC_NOTHING;
        QkCap gc = ipc->doms->domains[srv].caps[gift_slot];
        if (gc.kind == QK_CAP_NONE) return QK_IPC_NOTHING;
        if (gc.in_flight) return QK_IPC_BUSY;
    }

    QkCallMsg m = epo->ep.active;
    epo->ep.active.active = false;
    uint16_t to = m.from;
    if ((!dom_alive(ipc, to) || ipc->doms->domains[to].generation != m.gen) &&
        !IFLAW(ipc, QK_IFLAW_REPLY_NO_GENERATION)) {
        return QK_IPC_STALE;
    }

    uint32_t dst_slot = QK_NO_GIFT;
    if (has_gift) {
        QkCap gift = ipc->doms->domains[srv].caps[gift_slot];
        ipc->doms->domains[srv].caps[gift_slot] = (QkCap){};
        // Caller reserved a slot at call time.
        for (size_t s = 1; s < ipc->cap_slots; ++s) {
            if (ipc->doms->domains[to].caps[s].kind == QK_CAP_NONE) {
                ipc->doms->domains[to].caps[s] = gift;
                dst_slot = (uint32_t)s;
                break;
            }
        }
        if (dst_slot == QK_NO_GIFT && gift.kind == QK_CAP_ENDPOINT_CLIENT) {
            lose_sender(ipc, gift.target);
        }
    }
    if (!IFLAW(ipc, QK_IFLAW_NO_RESERVE) && ipc->doms->domains[to].reserved_slots > 0) {
        --ipc->doms->domains[to].reserved_slots;
    }
    ipc->thr[to] = QK_THR_ANSWERED_OK;
    ipc->thr_val[to] = val;
    ipc->thr_gift_slot[to] = dst_slot;
    return QK_IPC_OK;
}

enum QkIpcErr qk_ipc_drop_reply(QkIpc *ipc, uint16_t srv, uint32_t ep_slot) {
    if (srv >= ipc->doms->cap_domains) return QK_IPC_DEAD;
    if (ep_slot >= ipc->cap_slots) return QK_IPC_BAD_CAP;
    QkCap epc = ipc->doms->domains[srv].caps[ep_slot];
    if (epc.kind != QK_CAP_ENDPOINT_SERVER) return QK_IPC_BAD_CAP;
    QkObject *epo = qk_obj_deref(ipc, epc.target);
    if (!epo || epo->kind != QK_OBJ_ENDPOINT || !epo->ep.active.active) return QK_IPC_NOTHING;
    QkCallMsg m = epo->ep.active;
    epo->ep.active.active = false;
    if (IFLAW(ipc, QK_IFLAW_DROPPED_REPLY_LEAVES_CALLER)) return QK_IPC_OK;
    fail_call(ipc, m);
    return QK_IPC_OK;
}

enum QkIpcErr qk_ipc_call_returned(QkIpc *ipc, uint16_t dom, bool *out_ok, uint64_t *out_val, uint32_t *out_gift_slot) {
    if (dom >= ipc->doms->cap_domains) return QK_IPC_DEAD;
    if (ipc->thr[dom] != QK_THR_ANSWERED_OK && ipc->thr[dom] != QK_THR_ANSWERED_GONE) return QK_IPC_NOTHING;
    if (out_ok) *out_ok = (ipc->thr[dom] == QK_THR_ANSWERED_OK);
    if (out_val) *out_val = ipc->thr_val[dom];
    if (out_gift_slot) *out_gift_slot = ipc->thr_gift_slot[dom];
    ipc->thr[dom] = QK_THR_IDLE;
    return QK_IPC_OK;
}

enum QkIpcErr qk_ipc_close_cap(QkIpc *ipc, uint16_t dom, uint32_t slot) {
    if (!dom_alive(ipc, dom)) return QK_IPC_DEAD;
    if (slot >= ipc->cap_slots) return QK_IPC_NOTHING;
    QkCap c = ipc->doms->domains[dom].caps[slot];
    if (c.kind == QK_CAP_NONE) return QK_IPC_NOTHING;
    if (c.in_flight) return QK_IPC_BUSY;
    ipc->doms->domains[dom].caps[slot] = (QkCap){};
    if (c.kind == QK_CAP_ENDPOINT_CLIENT) lose_sender(ipc, c.target);
    if (c.kind == QK_CAP_ENDPOINT_SERVER) end_endpoint(ipc, c.target);
    return QK_IPC_OK;
}

void qk_ipc_domain_died(QkIpc *ipc, uint16_t dom) {
    if (dom >= ipc->doms->cap_domains) return;
    // Withdraw any queued call from `dom`, and fail callers on any endpoint served by `dom`.
    for (size_t i = 0; i < ipc->cap_objs; ++i) {
        QkObject *o = &ipc->objs[i];
        switch (o->kind) {
        case QK_OBJ_FREE:
        case QK_OBJ_SIGNAL:
            break;
        case QK_OBJ_ENDPOINT:
            if (o->ep.queue[dom].active) {
                o->ep.queue[dom].active = false;
#ifdef QK_CHECK_FLAWS
                ipc->has_limbo = false;
#endif
            }
            if (o->ep.server_dom == dom) {
                if (!IFLAW(ipc, QK_IFLAW_DEATH_LEAVES_CALLERS)) {
                    if (o->ep.active.active) {
                        QkCallMsg m = o->ep.active;
                        o->ep.active.active = false;
                        fail_call(ipc, m);
                    }
                    for (size_t c = 0; c < ipc->doms->cap_domains; ++c) {
                        if (o->ep.queue[c].active) {
                            QkCallMsg m = o->ep.queue[c];
                            o->ep.queue[c].active = false;
                            fail_call(ipc, m);
                        }
                    }
                } else {
                    o->ep.active.active = false;
                }
            }
            break;
        case QK_OBJ_WAITSET:
            if (o->ws.owner_dom == dom) {
                for (size_t m = 0; m < QK_WS_MAX_MEMBERS; ++m) o->ws.members[m] = (QkWsMember){};
                o->ws.ready_len = 0;
            }
            break;
        }
    }
    // Close all capabilities held by `dom`.
    for (size_t s = 0; s < ipc->cap_slots; ++s) {
        QkCap c = ipc->doms->domains[dom].caps[s];
        ipc->doms->domains[dom].caps[s] = (QkCap){};
        if (c.kind == QK_CAP_ENDPOINT_CLIENT) {
            bool counted = !(IFLAW(ipc, QK_IFLAW_IN_FLIGHT_NOT_COUNTED) && c.in_flight);
            if (counted && !IFLAW(ipc, QK_IFLAW_DEATH_KEEPS_SENDERS)) {
                lose_sender(ipc, c.target);
            }
        }
        if (c.kind == QK_CAP_ENDPOINT_SERVER && !IFLAW(ipc, QK_IFLAW_DEATH_LEAVES_CALLERS)) {
            end_endpoint(ipc, c.target);
        }
    }
    ipc->doms->domains[dom].reserved_slots = 0;
    ipc->thr[dom] = QK_THR_IDLE;
    ipc->thr_waitset[dom] = QK_NIL;
}

bool qk_ipc_reap(QkIpc *ipc, uint16_t *out_finished) {
    for (size_t d = 0; d < ipc->doms->cap_domains; ++d) {
        if (ipc->doms->domains[d].life == QK_LIFE_DYING && !ipc->swept[d]) {
            qk_ipc_domain_died(ipc, (uint16_t)d);
            ipc->swept[d] = true;
        }
    }
    uint16_t fin = UINT16_MAX;
    bool more = qk_domains_advance(ipc->doms, &fin);
    if (fin != UINT16_MAX) ipc->swept[fin] = false;
    if (out_finished) *out_finished = fin;
    return more;
}

enum QkIpcErr qk_ipc_watch(QkIpc *ipc, uint16_t dom, uint32_t ws_slot, uint32_t src_slot, uint64_t key) {
    if (!dom_alive(ipc, dom)) return QK_IPC_DEAD;
    if (ws_slot >= ipc->cap_slots || src_slot >= ipc->cap_slots) return QK_IPC_BAD_CAP;
    QkCap wsc = ipc->doms->domains[dom].caps[ws_slot];
    if (wsc.kind != QK_CAP_WAITSET) return QK_IPC_BAD_CAP;
    QkObject *wso = qk_obj_deref(ipc, wsc.target);
    if (!wso || wso->kind != QK_OBJ_WAITSET) return QK_IPC_BAD_CAP;

    QkCap sc = ipc->doms->domains[dom].caps[src_slot];
    enum QkWatchKind wk = QK_WATCH_NONE;
    bool already_happened = false;
    switch (sc.kind) {
    case QK_CAP_SIGNAL:
        wk = QK_WATCH_SIGNAL;
        break;
    case QK_CAP_ENDPOINT_SERVER: {
        wk = QK_WATCH_NO_SENDERS;
        QkObject *epo = qk_obj_deref(ipc, sc.target);
        if (epo && epo->kind == QK_OBJ_ENDPOINT && epo->ep.noticed_no_senders) {
            already_happened = true;
        }
        break;
    }
    case QK_CAP_NONE:
    case QK_CAP_OWN:
    case QK_CAP_CHILD:
    case QK_CAP_ENDPOINT_CLIENT:
    case QK_CAP_RAISER:
    case QK_CAP_WAITSET:
    case QK_CAP_LEASE:
    case QK_CAP_WINDOW:
    case QK_CAP_STREAM:
    case QK_CAP_MEMORY:
        return QK_IPC_BAD_CAP;
    }

    // A key names one member: unwatch and the ready queue both go by it.
    for (size_t m = 0; m < QK_WS_MAX_MEMBERS; ++m) {
        if (wso->ws.members[m].kind != QK_WATCH_NONE && wso->ws.members[m].key == key) return QK_IPC_BUSY;
    }
    size_t slot = QK_WS_MAX_MEMBERS;
    for (size_t m = 0; m < QK_WS_MAX_MEMBERS; ++m) {
        if (wso->ws.members[m].kind == QK_WATCH_NONE) {
            slot = m;
            break;
        }
    }
    if (slot == QK_WS_MAX_MEMBERS) return QK_IPC_BUSY;
    wso->ws.members[slot] = (QkWsMember){ .kind = wk, .source = sc.target, .key = key, .queued = false };
    if (already_happened && !IFLAW(ipc, QK_IFLAW_WATCH_MISSES_PAST)) {
        ws_fire_member(ipc, wsc.target, &wso->ws, slot);
    }
    return QK_IPC_OK;
}

enum QkIpcErr qk_ipc_unwatch(QkIpc *ipc, uint16_t dom, uint32_t ws_slot, uint64_t key) {
    if (!dom_alive(ipc, dom)) return QK_IPC_DEAD;
    if (ws_slot >= ipc->cap_slots) return QK_IPC_BAD_CAP;
    QkCap wsc = ipc->doms->domains[dom].caps[ws_slot];
    if (wsc.kind != QK_CAP_WAITSET) return QK_IPC_BAD_CAP;
    QkObject *wso = qk_obj_deref(ipc, wsc.target);
    if (!wso || wso->kind != QK_OBJ_WAITSET) return QK_IPC_BAD_CAP;

    bool found = false;
    for (size_t m = 0; m < QK_WS_MAX_MEMBERS; ++m) {
        if (wso->ws.members[m].kind != QK_WATCH_NONE && wso->ws.members[m].key == key) {
            wso->ws.members[m] = (QkWsMember){};
            found = true;
            break;
        }
    }
    if (!found) return QK_IPC_NOTHING;
    if (!IFLAW(ipc, QK_IFLAW_REMOVE_LEAVES_QUEUED)) {
        size_t w = 0;
        for (size_t r = 0; r < wso->ws.ready_len; ++r) {
            if (wso->ws.ready[r] != key) wso->ws.ready[w++] = wso->ws.ready[r];
        }
        wso->ws.ready_len = w;
    }
    return QK_IPC_OK;
}

enum QkIpcErr qk_ipc_raise(QkIpc *ipc, uint16_t dom, uint32_t raiser_slot) {
    if (!dom_alive(ipc, dom)) return QK_IPC_DEAD;
    if (raiser_slot >= ipc->cap_slots) return QK_IPC_BAD_CAP;
    QkCap c = ipc->doms->domains[dom].caps[raiser_slot];
    if (c.kind != QK_CAP_RAISER && c.kind != QK_CAP_SIGNAL) return QK_IPC_BAD_CAP;
    fire_source(ipc, QK_WATCH_SIGNAL, c.target);
    return QK_IPC_OK;
}

enum QkIpcErr qk_ipc_wait(QkIpc *ipc, uint16_t dom, uint32_t ws_slot, uint64_t deadline, bool *out_got, uint64_t *out_key) {
    if (out_got) *out_got = false;
    if (!dom_alive(ipc, dom)) return QK_IPC_DEAD;
    if (ipc->thr[dom] != QK_THR_IDLE) return QK_IPC_BUSY;
    if (ws_slot >= ipc->cap_slots) return QK_IPC_BAD_CAP;
    QkCap wsc = ipc->doms->domains[dom].caps[ws_slot];
    if (wsc.kind != QK_CAP_WAITSET) return QK_IPC_BAD_CAP;
    QkObject *wso = qk_obj_deref(ipc, wsc.target);
    if (!wso || wso->kind != QK_OBJ_WAITSET) return QK_IPC_BAD_CAP;

    if (ws_take(ipc, &wso->ws, out_key)) {
        if (out_got) *out_got = true;
        return QK_IPC_OK;
    }
    ipc->thr[dom] = QK_THR_PARKED;
    ipc->thr_deadline[dom] = deadline;
    ipc->thr_waitset[dom] = wsc.target;
    return QK_IPC_OK;
}

enum QkIpcErr qk_ipc_wait_resume(QkIpc *ipc, uint16_t dom, bool *out_got, uint64_t *out_key) {
    if (out_got) *out_got = false;
    if (dom >= ipc->doms->cap_domains) return QK_IPC_DEAD;
    if (ipc->thr[dom] != QK_THR_WOKEN) return QK_IPC_NOTHING;
    QkObject *wso = qk_obj_deref(ipc, ipc->thr_waitset[dom]);
    ipc->thr[dom] = QK_THR_IDLE;
    ipc->thr_waitset[dom] = QK_NIL;
    if (wso && wso->kind == QK_OBJ_WAITSET && ws_take(ipc, &wso->ws, out_key)) {
        if (out_got) *out_got = true;
    }
    return QK_IPC_OK;
}

enum QkIpcErr qk_ipc_wait_timeout(QkIpc *ipc, uint16_t dom) {
    if (dom >= ipc->doms->cap_domains) return QK_IPC_DEAD;
    if (ipc->thr[dom] != QK_THR_PARKED) return QK_IPC_NOTHING;
    ipc->thr[dom] = QK_THR_IDLE;
    ipc->thr_waitset[dom] = QK_NIL;
    return QK_IPC_OK;
}
