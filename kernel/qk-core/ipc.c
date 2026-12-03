// SPDX-License-Identifier: BSD-2-Clause
// Tagged-union object arena, synchronous capability IPC, Signals, and WaitSets.
// Freestanding C23.
//
// Capabilities are the only authority here. No object records an owner: an Endpoint
// is served by whoever holds its server capability, a WaitSet wakes whoever sleeps on
// it, and each object is freed with the capability that stands for it.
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
        ipc->call_ep[i] = QK_NIL;
        ipc->q_next[i] = QK_NO_DOM;
        ipc->q_prev[i] = QK_NO_DOM;
    }
}

// ---- Object arena ----------------------------------------------------------

bool qk_obj_alloc(QkIpc *ipc, enum QkObjKind kind, QkHandle *out) {
    for (size_t i = 0; i < ipc->cap_objs; ++i) {
        // A slot at its last generation is retired, so no old handle comes true again.
        if (ipc->objs[i].kind != QK_OBJ_FREE || ipc->objs[i].gen == QK_GEN_LAST) continue;
        uint32_t gen = ipc->objs[i].gen + 1u;
        ipc->objs[i] = (QkObject){ .kind = kind, .gen = gen };
        if (out) *out = (QkHandle){ .index = (uint16_t)i, .gen = gen };
        return true;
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
    if (!o || IFLAW(ipc, QK_IFLAW_OBJECT_NEVER_FREED)) return;
    uint32_t gen = o->gen;
    *o = (QkObject){ .kind = QK_OBJ_FREE, .gen = gen };
}

static QkEndpointObj *ep_of(QkIpc *ipc, QkHandle h) {
    QkObject *o = qk_obj_deref(ipc, h);
    return (o && o->kind == QK_OBJ_ENDPOINT) ? &o->ep : nullptr;
}

static QkSignalObj *sig_of(QkIpc *ipc, QkHandle h) {
    QkObject *o = qk_obj_deref(ipc, h);
    return (o && o->kind == QK_OBJ_SIGNAL) ? &o->sig : nullptr;
}

static QkWaitSetObj *ws_of(QkIpc *ipc, QkHandle h) {
    QkObject *o = qk_obj_deref(ipc, h);
    return (o && o->kind == QK_OBJ_WAITSET) ? &o->ws : nullptr;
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

// ---- WaitSets --------------------------------------------------------------

static void ws_fire_member(QkIpc *ipc, QkWaitSetObj *ws, size_t m) {
    QkWsMember *mem = &ws->members[m];
    if (mem->queued && !IFLAW(ipc, QK_IFLAW_NO_COALESCE)) return;
    mem->queued = true;
    if (ws->ready_len < QK_WS_MAX_READY) {
        ws->ready[ws->ready_len++] = mem->key;
    }
    uint16_t w = ws->waiter;
    if (w < ipc->doms->cap_domains && ipc->thr[w] == QK_THR_PARKED &&
        !IFLAW(ipc, QK_IFLAW_NO_WAKE_ON_RAISE)) {
        ipc->thr[w] = QK_THR_WOKEN;
    }
}

static void fire(QkIpc *ipc, QkWatchRef r) {
    if (!r.on) return;
    QkWaitSetObj *ws = ws_of(ipc, r.ws);
    if (ws && r.member < QK_WS_MAX_MEMBERS && ws->members[r.member].kind != QK_WATCH_NONE) {
        ws_fire_member(ipc, ws, r.member);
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

// The source's own note of who watches it, for a member of this kind.
static QkWatchRef *ref_of(QkIpc *ipc, enum QkWatchKind kind, QkHandle source) {
    switch (kind) {
    case QK_WATCH_SIGNAL: {
        QkSignalObj *sig = sig_of(ipc, source);
        return sig ? &sig->on_raise : nullptr;
    }
    case QK_WATCH_NO_SENDERS: {
        QkEndpointObj *ep = ep_of(ipc, source);
        return ep ? &ep->on_no_senders : nullptr;
    }
    case QK_WATCH_ENDPOINT_CALL: {
        QkEndpointObj *ep = ep_of(ipc, source);
        return ep ? &ep->on_call : nullptr;
    }
    case QK_WATCH_NONE:
        break;
    }
    return nullptr;
}

// Takes a member out: its source stops pointing here, and what it had made ready goes.
static void ws_remove_member(QkIpc *ipc, QkWaitSetObj *ws, size_t m) {
    QkWsMember mem = ws->members[m];
    if (mem.kind == QK_WATCH_NONE) return;
    QkWatchRef *ref = ref_of(ipc, mem.kind, mem.source);
    if (ref) *ref = (QkWatchRef){};
    ws->members[m] = (QkWsMember){};
    if (!IFLAW(ipc, QK_IFLAW_REMOVE_LEAVES_QUEUED)) {
        size_t w = 0;
        for (size_t r = 0; r < ws->ready_len; ++r) {
            if (ws->ready[r] != mem.key) ws->ready[w++] = ws->ready[r];
        }
        ws->ready_len = w;
    }
}

// A source is going: whoever watched it stops.
static void unwatch_ref(QkIpc *ipc, QkWatchRef r) {
    if (!r.on) return;
    QkWaitSetObj *ws = ws_of(ipc, r.ws);
    if (ws && r.member < QK_WS_MAX_MEMBERS) ws_remove_member(ipc, ws, r.member);
}

// ---- The caller queue ------------------------------------------------------

static void q_push(QkIpc *ipc, QkHandle ep_h, QkEndpointObj *ep, uint16_t d) {
    ipc->call_ep[d] = ep_h;
    ipc->q_next[d] = QK_NO_DOM;
    ipc->q_prev[d] = ep->q_tail;
    if (ep->q_tail == QK_NO_DOM) ep->q_head = d;
    else ipc->q_next[ep->q_tail] = d;
    ep->q_tail = d;
}

static void q_unlink(QkIpc *ipc, QkEndpointObj *ep, uint16_t d) {
    uint16_t before = ipc->q_prev[d];
    uint16_t after = ipc->q_next[d];
    if (before == QK_NO_DOM) ep->q_head = after;
    else ipc->q_next[before] = after;
    if (after == QK_NO_DOM) ep->q_tail = before;
    else ipc->q_prev[after] = before;
    ipc->q_next[d] = QK_NO_DOM;
    ipc->q_prev[d] = QK_NO_DOM;
    ipc->call_ep[d] = QK_NIL;
    ipc->call[d].active = false;
}

// ---- Making objects and the first capabilities to them ---------------------

bool qk_ipc_new_endpoint(QkIpc *ipc, QkHandle *out_ep) {
    QkHandle h = QK_NIL;
    if (!qk_obj_alloc(ipc, QK_OBJ_ENDPOINT, &h)) return false;
    QkEndpointObj *ep = ep_of(ipc, h);
    if (!ep) return false;
    ep->q_head = QK_NO_DOM;
    ep->q_tail = QK_NO_DOM;
    if (out_ep) *out_ep = h;
    return true;
}

bool qk_ipc_new_signal(QkIpc *ipc, QkHandle *out_sig) {
    QkHandle h = QK_NIL;
    if (!qk_obj_alloc(ipc, QK_OBJ_SIGNAL, &h)) return false;
    if (out_sig) *out_sig = h;
    return true;
}

bool qk_ipc_new_waitset(QkIpc *ipc, QkHandle *out_ws) {
    QkHandle h = QK_NIL;
    if (!qk_obj_alloc(ipc, QK_OBJ_WAITSET, &h)) return false;
    QkWaitSetObj *ws = ws_of(ipc, h);
    if (!ws) return false;
    ws->waiter = QK_NO_DOM;
    if (out_ws) *out_ws = h;
    return true;
}

bool qk_ipc_grant_client(QkIpc *ipc, uint16_t dom, uint32_t slot, QkHandle ep_h, uint64_t badge) {
    QkEndpointObj *ep = ep_of(ipc, ep_h);
    if (!ep) return false;
    QkCap cap = { .kind = QK_CAP_ENDPOINT_CLIENT, .target = ep_h, .badge = badge };
    if (!qk_domain_grant(ipc->doms, dom, slot, cap)) return false;
    ++ep->senders;
    return true;
}

// An Endpoint has one server capability, ever: it can move, and can't be copied.
bool qk_ipc_grant_server(QkIpc *ipc, uint16_t dom, uint32_t slot, QkHandle ep_h) {
    QkEndpointObj *ep = ep_of(ipc, ep_h);
    if (!ep || ep->has_server) return false;
    QkCap cap = { .kind = QK_CAP_ENDPOINT_SERVER, .target = ep_h };
    if (!qk_domain_grant(ipc->doms, dom, slot, cap)) return false;
    ep->has_server = true;
    return true;
}

// ---- Calls -----------------------------------------------------------------

static void lose_sender(QkIpc *ipc, QkHandle ep_h) {
    QkEndpointObj *ep = ep_of(ipc, ep_h);
    if (!ep) return;
    if (ep->senders > 0) --ep->senders;
    if (ep->senders == 0 && !ep->noticed_no_senders) {
        ep->noticed_no_senders = true;
        fire(ipc, ep->on_no_senders);
    }
}

enum QkIpcErr qk_ipc_call(QkIpc *ipc, uint16_t from, uint32_t ep_slot, uint64_t arg, uint32_t gift_slot) {
    if (!dom_alive(ipc, from) || ipc->thr[from] != QK_THR_IDLE) return QK_IPC_BUSY;
    if (ep_slot >= ipc->cap_slots) return QK_IPC_BAD_CAP;
    QkCap epc = ipc->doms->domains[from].caps[ep_slot];
    if (epc.kind != QK_CAP_ENDPOINT_CLIENT) return QK_IPC_BAD_CAP;
    QkEndpointObj *ep = ep_of(ipc, epc.target);
    if (!ep || !ep->has_server) return QK_IPC_GONE;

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
    ipc->call[from] = m;
    q_push(ipc, epc.target, ep, from);
    if (!IFLAW(ipc, QK_IFLAW_CALL_WAKES_NOBODY)) fire(ipc, ep->on_call);
    return QK_IPC_OK;
}

enum QkIpcErr qk_ipc_try_recv(QkIpc *ipc, uint16_t srv, uint32_t ep_slot,
                              uint16_t *out_from, uint64_t *out_arg, uint32_t *out_gift_slot) {
    if (out_gift_slot) *out_gift_slot = QK_NO_GIFT;
    if (!dom_alive(ipc, srv)) return QK_IPC_DEAD;
    if (ep_slot >= ipc->cap_slots) return QK_IPC_BAD_CAP;
    QkCap epc = ipc->doms->domains[srv].caps[ep_slot];
    if (epc.kind != QK_CAP_ENDPOINT_SERVER) return QK_IPC_BAD_CAP;
    QkEndpointObj *ep = ep_of(ipc, epc.target);
    if (!ep) return QK_IPC_BAD_CAP;
    if (ep->active.active) return QK_IPC_BUSY;

    // First come, first served.
    uint16_t idx = IFLAW(ipc, QK_IFLAW_LAST_CALLER_FIRST) ? ep->q_tail : ep->q_head;
    if (idx == QK_NO_DOM) return QK_IPC_NOTHING;

    QkCallMsg m = ipc->call[idx];
    uint32_t dst_slot = QK_NO_GIFT;
    if (m.has_gift) {
        QkCap held = ipc->doms->domains[idx].caps[m.gift_slot];
        held.in_flight = false;
        if (!find_free_slot(ipc, srv, &dst_slot)) {
            if (IFLAW(ipc, QK_IFLAW_FULL_TABLE_DROPS_GIFT)) {
                ipc->doms->domains[idx].caps[m.gift_slot] = (QkCap){};
                q_unlink(ipc, ep, idx);
                m.has_gift = false;
                ep->active = m;
                if (held.kind == QK_CAP_ENDPOINT_CLIENT) lose_sender(ipc, held.target);
                if (out_from) *out_from = m.from;
                if (out_arg) *out_arg = m.arg;
                return QK_IPC_OK;
            }
            // The call keeps its place at the head until the server makes room.
            return QK_IPC_FULL;
        }
        ipc->doms->domains[srv].caps[dst_slot] = held;
        if (!IFLAW(ipc, QK_IFLAW_GIFT_COPIED)) {
            ipc->doms->domains[idx].caps[m.gift_slot] = (QkCap){};
        } else {
            ipc->doms->domains[idx].caps[m.gift_slot].in_flight = false;
        }
        if (IFLAW(ipc, QK_IFLAW_IN_FLIGHT_NOT_COUNTED) && held.kind == QK_CAP_ENDPOINT_CLIENT) {
            QkEndpointObj *t = ep_of(ipc, held.target);
            if (t) ++t->senders;
        }
        if (IFLAW(ipc, QK_IFLAW_GIFT_COPIED) && held.kind == QK_CAP_ENDPOINT_CLIENT) {
            QkEndpointObj *t = ep_of(ipc, held.target);
            if (t) ++t->senders;
        }
    }
#ifdef QK_CHECK_FLAWS
    else if (ipc->has_limbo) {
        if (!find_free_slot(ipc, srv, &dst_slot)) return QK_IPC_FULL;
        ipc->doms->domains[srv].caps[dst_slot] = ipc->limbo;
        ipc->has_limbo = false;
    }
#endif

    q_unlink(ipc, ep, idx);
    m.has_gift = false;
    ep->active = m;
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
            QkEndpointObj *t = ep_of(ipc, c->target);
            if (t) ++t->senders;
        }
    }
    if (!IFLAW(ipc, QK_IFLAW_NO_RESERVE) && ipc->doms->domains[to].reserved_slots > 0) {
        --ipc->doms->domains[to].reserved_slots;
    }
    ipc->thr[to] = QK_THR_ANSWERED_GONE;
    ipc->thr_val[to] = QK_REFUSED;
    ipc->thr_gift_slot[to] = QK_NO_GIFT;
}

// ---- Capabilities ending ---------------------------------------------------

// The server capability is gone: nobody can ever answer. Everyone waiting hears so,
// whoever watched stops, and the Endpoint is freed. Client capabilities to it are now
// stale, and a call on one is refused.
static void end_endpoint(QkIpc *ipc, QkHandle ep_h) {
    QkEndpointObj *ep = ep_of(ipc, ep_h);
    if (!ep) return;
    ep->has_server = false;
    if (ep->active.active) {
        QkCallMsg m = ep->active;
        ep->active.active = false;
        fail_call(ipc, m);
    }
    while (ep->q_head != QK_NO_DOM) {
        uint16_t d = ep->q_head;
        QkCallMsg m = ipc->call[d];
        q_unlink(ipc, ep, d);
        fail_call(ipc, m);
    }
    unwatch_ref(ipc, ep->on_call);
    unwatch_ref(ipc, ep->on_no_senders);
    qk_obj_free(ipc, ep_h);
}

static void end_signal(QkIpc *ipc, QkHandle sig_h) {
    QkSignalObj *sig = sig_of(ipc, sig_h);
    if (!sig) return;
    unwatch_ref(ipc, sig->on_raise);
    qk_obj_free(ipc, sig_h);
}

static void end_waitset(QkIpc *ipc, QkHandle ws_h) {
    QkWaitSetObj *ws = ws_of(ipc, ws_h);
    if (!ws) return;
    for (size_t m = 0; m < QK_WS_MAX_MEMBERS; ++m) ws_remove_member(ipc, ws, m);
    qk_obj_free(ipc, ws_h);
}

// A capability has left the last table it was in.
static void drop_cap(QkIpc *ipc, QkCap c) {
    switch (c.kind) {
    case QK_CAP_ENDPOINT_CLIENT: lose_sender(ipc, c.target); break;
    case QK_CAP_ENDPOINT_SERVER: end_endpoint(ipc, c.target); break;
    case QK_CAP_SIGNAL: end_signal(ipc, c.target); break;
    case QK_CAP_WAITSET: end_waitset(ipc, c.target); break;
    case QK_CAP_NONE:
    case QK_CAP_OWN:
    case QK_CAP_CHILD:
    case QK_CAP_RAISER:
    case QK_CAP_LEASE:
    case QK_CAP_WINDOW:
    case QK_CAP_STREAM:
    case QK_CAP_MEMORY:
        break;
    }
}

enum QkIpcErr qk_ipc_reply(QkIpc *ipc, uint16_t srv, uint32_t ep_slot, uint64_t val, uint32_t gift_slot) {
    if (!dom_alive(ipc, srv)) return QK_IPC_DEAD;
    if (ep_slot >= ipc->cap_slots) return QK_IPC_BAD_CAP;
    QkCap epc = ipc->doms->domains[srv].caps[ep_slot];
    if (epc.kind != QK_CAP_ENDPOINT_SERVER) return QK_IPC_BAD_CAP;
    QkEndpointObj *ep = ep_of(ipc, epc.target);
    if (!ep || !ep->active.active) return QK_IPC_NOTHING;

    bool has_gift = (gift_slot != QK_NO_GIFT);
    if (has_gift) {
        if (gift_slot >= ipc->cap_slots) return QK_IPC_NOTHING;
        QkCap gc = ipc->doms->domains[srv].caps[gift_slot];
        if (gc.kind == QK_CAP_NONE) return QK_IPC_NOTHING;
        if (gc.in_flight) return QK_IPC_BUSY;
    }

    QkCallMsg m = ep->active;
    ep->active.active = false;
    uint16_t to = m.from;
    if ((!dom_alive(ipc, to) || ipc->doms->domains[to].generation != m.gen) &&
        !IFLAW(ipc, QK_IFLAW_REPLY_NO_GENERATION)) {
        return QK_IPC_STALE;
    }

    // The answer is recorded before the gift moves: the gift may be this Endpoint's own
    // server capability, and whatever becomes of that, this call was answered.
    if (!IFLAW(ipc, QK_IFLAW_NO_RESERVE) && ipc->doms->domains[to].reserved_slots > 0) {
        --ipc->doms->domains[to].reserved_slots;
    }
    ipc->thr[to] = QK_THR_ANSWERED_OK;
    ipc->thr_val[to] = val;
    ipc->thr_gift_slot[to] = QK_NO_GIFT;

    if (has_gift) {
        QkCap gift = ipc->doms->domains[srv].caps[gift_slot];
        ipc->doms->domains[srv].caps[gift_slot] = (QkCap){};
        // Caller reserved a slot at call time.
        uint32_t dst_slot = QK_NO_GIFT;
        for (size_t s = 1; s < ipc->cap_slots; ++s) {
            if (ipc->doms->domains[to].caps[s].kind == QK_CAP_NONE) {
                ipc->doms->domains[to].caps[s] = gift;
                dst_slot = (uint32_t)s;
                break;
            }
        }
        if (dst_slot == QK_NO_GIFT) drop_cap(ipc, gift);
        ipc->thr_gift_slot[to] = dst_slot;
    }
    return QK_IPC_OK;
}

enum QkIpcErr qk_ipc_drop_reply(QkIpc *ipc, uint16_t srv, uint32_t ep_slot) {
    if (srv >= ipc->doms->cap_domains) return QK_IPC_DEAD;
    if (ep_slot >= ipc->cap_slots) return QK_IPC_BAD_CAP;
    QkCap epc = ipc->doms->domains[srv].caps[ep_slot];
    if (epc.kind != QK_CAP_ENDPOINT_SERVER) return QK_IPC_BAD_CAP;
    QkEndpointObj *ep = ep_of(ipc, epc.target);
    if (!ep || !ep->active.active) return QK_IPC_NOTHING;
    QkCallMsg m = ep->active;
    ep->active.active = false;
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
    drop_cap(ipc, c);
    return QK_IPC_OK;
}

void qk_ipc_domain_died(QkIpc *ipc, uint16_t dom) {
    if (dom >= ipc->doms->cap_domains) return;
    // A call it had queued is withdrawn. One already taken stays with the server, whose
    // reply will find nobody.
    if (ipc->call[dom].active) {
        QkEndpointObj *ep = ep_of(ipc, ipc->call_ep[dom]);
        if (ep) q_unlink(ipc, ep, dom);
        ipc->call[dom].active = false;
#ifdef QK_CHECK_FLAWS
        ipc->has_limbo = false;
#endif
    }
    // Every capability it held ends, in flight or not, and what stood on them with it.
    for (size_t s = 0; s < ipc->cap_slots; ++s) {
        QkCap c = ipc->doms->domains[dom].caps[s];
        ipc->doms->domains[dom].caps[s] = (QkCap){};
        if (c.kind == QK_CAP_ENDPOINT_CLIENT) {
            bool counted = !(IFLAW(ipc, QK_IFLAW_IN_FLIGHT_NOT_COUNTED) && c.in_flight);
            if (counted && !IFLAW(ipc, QK_IFLAW_DEATH_KEEPS_SENDERS)) lose_sender(ipc, c.target);
        } else if (c.kind == QK_CAP_ENDPOINT_SERVER && IFLAW(ipc, QK_IFLAW_DEATH_LEAVES_CALLERS)) {
            QkEndpointObj *ep = ep_of(ipc, c.target);
            if (ep) ep->active.active = false;
        } else {
            drop_cap(ipc, c);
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

// ---- Watching and waiting --------------------------------------------------

enum QkIpcErr qk_ipc_watch(QkIpc *ipc, uint16_t dom, uint32_t ws_slot, uint32_t src_slot, uint64_t key, bool calls) {
    if (!dom_alive(ipc, dom)) return QK_IPC_DEAD;
    if (ws_slot >= ipc->cap_slots || src_slot >= ipc->cap_slots) return QK_IPC_BAD_CAP;
    QkCap wsc = ipc->doms->domains[dom].caps[ws_slot];
    if (wsc.kind != QK_CAP_WAITSET) return QK_IPC_BAD_CAP;
    QkWaitSetObj *ws = ws_of(ipc, wsc.target);
    if (!ws) return QK_IPC_BAD_CAP;

    QkCap sc = ipc->doms->domains[dom].caps[src_slot];
    enum QkWatchKind wk = QK_WATCH_NONE;
    bool already_happened = false;
    switch (sc.kind) {
    case QK_CAP_SIGNAL:
        if (calls) return QK_IPC_BAD_CAP;
        wk = QK_WATCH_SIGNAL;
        break;
    case QK_CAP_ENDPOINT_SERVER: {
        QkEndpointObj *ep = ep_of(ipc, sc.target);
        if (!ep) return QK_IPC_BAD_CAP;
        wk = calls ? QK_WATCH_ENDPOINT_CALL : QK_WATCH_NO_SENDERS;
        already_happened = calls ? (ep->q_head != QK_NO_DOM) : ep->noticed_no_senders;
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
    // A source tells one watcher of each thing it reports.
    QkWatchRef *ref = ref_of(ipc, wk, sc.target);
    if (!ref) return QK_IPC_BAD_CAP;
    if (ref->on) return QK_IPC_BUSY;

    // A key names one member: unwatch and the ready queue both go by it.
    for (size_t m = 0; m < QK_WS_MAX_MEMBERS; ++m) {
        if (ws->members[m].kind != QK_WATCH_NONE && ws->members[m].key == key) return QK_IPC_BUSY;
    }
    size_t slot = QK_WS_MAX_MEMBERS;
    for (size_t m = 0; m < QK_WS_MAX_MEMBERS; ++m) {
        if (ws->members[m].kind == QK_WATCH_NONE) {
            slot = m;
            break;
        }
    }
    if (slot == QK_WS_MAX_MEMBERS) return QK_IPC_BUSY;
    ws->members[slot] = (QkWsMember){ .kind = wk, .source = sc.target, .key = key, .queued = false };
    *ref = (QkWatchRef){ .on = true, .member = (uint8_t)slot, .ws = wsc.target };
    if (already_happened && !IFLAW(ipc, QK_IFLAW_WATCH_MISSES_PAST)) {
        ws_fire_member(ipc, ws, slot);
    }
    return QK_IPC_OK;
}

enum QkIpcErr qk_ipc_unwatch(QkIpc *ipc, uint16_t dom, uint32_t ws_slot, uint64_t key) {
    if (!dom_alive(ipc, dom)) return QK_IPC_DEAD;
    if (ws_slot >= ipc->cap_slots) return QK_IPC_BAD_CAP;
    QkCap wsc = ipc->doms->domains[dom].caps[ws_slot];
    if (wsc.kind != QK_CAP_WAITSET) return QK_IPC_BAD_CAP;
    QkWaitSetObj *ws = ws_of(ipc, wsc.target);
    if (!ws) return QK_IPC_BAD_CAP;

    for (size_t m = 0; m < QK_WS_MAX_MEMBERS; ++m) {
        if (ws->members[m].kind != QK_WATCH_NONE && ws->members[m].key == key) {
            ws_remove_member(ipc, ws, m);
            return QK_IPC_OK;
        }
    }
    return QK_IPC_NOTHING;
}

enum QkIpcErr qk_ipc_raise(QkIpc *ipc, uint16_t dom, uint32_t raiser_slot) {
    if (!dom_alive(ipc, dom)) return QK_IPC_DEAD;
    if (raiser_slot >= ipc->cap_slots) return QK_IPC_BAD_CAP;
    QkCap c = ipc->doms->domains[dom].caps[raiser_slot];
    if (c.kind != QK_CAP_RAISER && c.kind != QK_CAP_SIGNAL) return QK_IPC_BAD_CAP;
    QkSignalObj *sig = sig_of(ipc, c.target);
    if (!sig) return QK_IPC_GONE;
    fire(ipc, sig->on_raise);
    return QK_IPC_OK;
}

enum QkIpcErr qk_ipc_wait(QkIpc *ipc, uint16_t dom, uint32_t ws_slot, uint64_t deadline, bool *out_got, uint64_t *out_key) {
    if (out_got) *out_got = false;
    if (!dom_alive(ipc, dom)) return QK_IPC_DEAD;
    if (ipc->thr[dom] != QK_THR_IDLE) return QK_IPC_BUSY;
    if (ws_slot >= ipc->cap_slots) return QK_IPC_BAD_CAP;
    QkCap wsc = ipc->doms->domains[dom].caps[ws_slot];
    if (wsc.kind != QK_CAP_WAITSET) return QK_IPC_BAD_CAP;
    QkWaitSetObj *ws = ws_of(ipc, wsc.target);
    if (!ws) return QK_IPC_BAD_CAP;

    if (ws_take(ipc, ws, out_key)) {
        if (out_got) *out_got = true;
        return QK_IPC_OK;
    }
    ipc->thr[dom] = QK_THR_PARKED;
    ipc->thr_deadline[dom] = deadline;
    ipc->thr_waitset[dom] = wsc.target;
    ws->waiter = dom;
    return QK_IPC_OK;
}

enum QkIpcErr qk_ipc_wait_resume(QkIpc *ipc, uint16_t dom, bool *out_got, uint64_t *out_key) {
    if (out_got) *out_got = false;
    if (dom >= ipc->doms->cap_domains) return QK_IPC_DEAD;
    if (ipc->thr[dom] != QK_THR_WOKEN) return QK_IPC_NOTHING;
    QkWaitSetObj *ws = ws_of(ipc, ipc->thr_waitset[dom]);
    ipc->thr[dom] = QK_THR_IDLE;
    ipc->thr_waitset[dom] = QK_NIL;
    if (ws) {
        ws->waiter = QK_NO_DOM;
        if (ws_take(ipc, ws, out_key) && out_got) *out_got = true;
    }
    return QK_IPC_OK;
}

enum QkIpcErr qk_ipc_wait_timeout(QkIpc *ipc, uint16_t dom) {
    if (dom >= ipc->doms->cap_domains) return QK_IPC_DEAD;
    if (ipc->thr[dom] != QK_THR_PARKED) return QK_IPC_NOTHING;
    QkWaitSetObj *ws = ws_of(ipc, ipc->thr_waitset[dom]);
    if (ws) ws->waiter = QK_NO_DOM;
    ipc->thr[dom] = QK_THR_IDLE;
    ipc->thr_waitset[dom] = QK_NIL;
    return QK_IPC_OK;
}
