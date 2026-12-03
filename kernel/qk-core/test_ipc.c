// SPDX-License-Identifier: BSD-2-Clause
// State-space search and scripted cases for kernel/qk-core/ipc.c.
// Seeded flaws are verified externally by tools/check_flaws.py.
#include "qk_ipc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Helper: fresh 3-domain machine (0 = client A, 1 = server, 2 = client B) with 4 slots (1..3 usable).
typedef struct {
    QkDomainTable doms;
    QkIpc ipc;
    QkHandle ep;
    QkHandle sig;
    QkHandle ws;
} Env;

static void env_init(Env *e) {
    qk_domains_init(&e->doms, 3, 0, 16);
    QkHandle c1 = {}, c2 = {};
    qk_domains_create(&e->doms, 0, 4, &c1);
    qk_domains_create(&e->doms, 0, 4, &c2);
    qk_ipc_init(&e->ipc, &e->doms, 8, 4); // slots 1, 2, 3

    qk_ipc_new_endpoint(&e->ipc, &e->ep);
    qk_ipc_new_signal(&e->ipc, &e->sig);
    qk_ipc_new_waitset(&e->ipc, &e->ws);

    // Server (dom 1): slot 1 = Server EP, slot 2 = WaitSet, slot 3 = free (or Signal)
    qk_ipc_grant_server(&e->ipc, 1, 1, e->ep);
    qk_domain_grant(&e->doms, 1, 2, (QkCap){ .kind = QK_CAP_WAITSET, .target = e->ws });
    // Client A (dom 0): slot 1 = Client EP, slot 2 = Raiser
    qk_ipc_grant_client(&e->ipc, 0, 1, e->ep, 0xaa);
    qk_domain_grant(&e->doms, 0, 2, (QkCap){ .kind = QK_CAP_RAISER, .target = e->sig });
    // Client B (dom 2): slot 1 = Client EP
    qk_ipc_grant_client(&e->ipc, 2, 1, e->ep, 0xbb);
}

// ===========================================================================
// Scripted cases. Each was a defect found in review, and some need what the search
// leaves out, such as a retired slot or a domain number out of range.
static bool test_fixed(const char **why) {
    // Closing the server cap answers everyone waiting, and later calls are refused.
    {
        Env e = {};
        env_init(&e);
        uint16_t from = 0;
        qk_ipc_call(&e.ipc, 0, 1, 1, QK_NO_GIFT);
        qk_ipc_try_recv(&e.ipc, 1, 1, &from, nullptr, nullptr);
        qk_ipc_call(&e.ipc, 2, 1, 2, QK_NO_GIFT);
        if (qk_ipc_close_cap(&e.ipc, 1, 1) != QK_IPC_OK ||
            e.ipc.thr[0] != QK_THR_ANSWERED_GONE || e.ipc.thr[2] != QK_THR_ANSWERED_GONE) {
            *why = "closing the server cap left a caller waiting";
            return false;
        }
        bool ok = true;
        qk_ipc_call_returned(&e.ipc, 0, &ok, nullptr, nullptr);
        if (ok || qk_ipc_call(&e.ipc, 0, 1, 3, QK_NO_GIFT) != QK_IPC_GONE) {
            *why = "a call was accepted on an endpoint with no server";
            return false;
        }
    }
    // A server dying takes its endpoint with it, whoever later lives at its index.
    {
        Env e = {};
        env_init(&e);
        e.doms.domains[1].life = QK_LIFE_DYING;
        while (qk_ipc_reap(&e.ipc, nullptr)) {}
        QkHandle again = {};
        if (qk_domains_create(&e.doms, 0, 1, &again) != QK_DOM_OK || again.index != 1 ||
            qk_ipc_call(&e.ipc, 0, 1, 1, QK_NO_GIFT) != QK_IPC_GONE) {
            *why = "a dead endpoint came back when its server's index was reused";
            return false;
        }
    }
    // One key, one member.
    {
        Env e = {};
        env_init(&e);
        qk_domain_grant(&e.doms, 1, 3, (QkCap){ .kind = QK_CAP_SIGNAL, .target = e.sig });
        if (qk_ipc_watch(&e.ipc, 1, 2, 3, 5, false) != QK_IPC_OK || qk_ipc_watch(&e.ipc, 1, 2, 1, 5, false) != QK_IPC_BUSY) {
            *why = "two members took one key";
            return false;
        }
    }
    // A waiter is woken only by the WaitSet it sleeps on.
    {
        Env e = {};
        env_init(&e);
        QkHandle other = {};
        qk_ipc_new_waitset(&e.ipc, &other);
        qk_domain_close_cap(&e.doms, 1, 1, nullptr);
        qk_domain_grant(&e.doms, 1, 1, (QkCap){ .kind = QK_CAP_WAITSET, .target = other });
        qk_domain_grant(&e.doms, 1, 3, (QkCap){ .kind = QK_CAP_SIGNAL, .target = e.sig });
        qk_ipc_watch(&e.ipc, 1, 1, 3, 9, false); // the other set watches the signal
        bool got = true;
        qk_ipc_wait(&e.ipc, 1, 2, 0, &got, nullptr); // and the server sleeps on the first
        qk_ipc_raise(&e.ipc, 0, 2);
        if (got || e.ipc.thr[1] != QK_THR_PARKED) {
            *why = "a waiter was woken by a WaitSet it wasn't sleeping on";
            return false;
        }
    }
    // A server capability can be given away: the endpoint is served by whoever holds
    // it, and outlives the domain that gave it.
    {
        Env e = {};
        env_init(&e);
        QkHandle ep2 = {};
        qk_ipc_new_endpoint(&e.ipc, &ep2);
        qk_ipc_grant_server(&e.ipc, 2, 2, ep2);
        qk_ipc_close_cap(&e.ipc, 1, 2);
        qk_ipc_grant_client(&e.ipc, 1, 2, ep2, 0);
        uint32_t at = QK_NO_GIFT;
        uint16_t from = 9;
        if (qk_ipc_call(&e.ipc, 1, 2, 0, 1) != QK_IPC_OK ||
            qk_ipc_try_recv(&e.ipc, 2, 2, nullptr, nullptr, &at) != QK_IPC_OK || at != 3 ||
            qk_ipc_reply(&e.ipc, 2, 2, 0, QK_NO_GIFT) != QK_IPC_OK) {
            *why = "a server capability could not be given";
            return false;
        }
        qk_ipc_call_returned(&e.ipc, 1, nullptr, nullptr, nullptr);
        if (qk_ipc_call(&e.ipc, 0, 1, 7, QK_NO_GIFT) != QK_IPC_OK ||
            qk_ipc_try_recv(&e.ipc, 1, 1, nullptr, nullptr, nullptr) != QK_IPC_BAD_CAP ||
            qk_ipc_try_recv(&e.ipc, 2, at, &from, nullptr, nullptr) != QK_IPC_OK || from != 0) {
            *why = "a given endpoint was not served by its new holder";
            return false;
        }
        e.doms.domains[1].life = QK_LIFE_DYING;
        while (qk_ipc_reap(&e.ipc, nullptr)) {}
        if (e.ipc.thr[0] != QK_THR_CALLING || qk_ipc_reply(&e.ipc, 2, at, 0, QK_NO_GIFT) != QK_IPC_OK ||
            e.ipc.thr[0] != QK_THR_ANSWERED_OK) {
            *why = "a given endpoint died with the domain that gave it";
            return false;
        }
    }
    // A WaitSet wakes whoever sleeps on it, not whoever it was made for.
    {
        Env e = {};
        env_init(&e);
        QkCap wsc = {};
        qk_domain_close_cap(&e.doms, 1, 2, &wsc);
        qk_domain_grant(&e.doms, 2, 2, wsc);
        qk_domain_grant(&e.doms, 2, 3, (QkCap){ .kind = QK_CAP_SIGNAL, .target = e.sig });
        bool got = true;
        qk_ipc_watch(&e.ipc, 2, 2, 3, 4, false);
        qk_ipc_wait(&e.ipc, 2, 2, 100, &got, nullptr);
        qk_ipc_raise(&e.ipc, 0, 2);
        if (e.ipc.thr[2] != QK_THR_WOKEN || e.ipc.thr[1] != QK_THR_IDLE) {
            *why = "a moved WaitSet did not wake its new holder";
            return false;
        }
    }
    // A source tells one watcher, and calls already waiting count when the watch is set.
    {
        Env e = {};
        env_init(&e);
        QkHandle other = {};
        qk_ipc_new_waitset(&e.ipc, &other);
        qk_domain_grant(&e.doms, 1, 3, (QkCap){ .kind = QK_CAP_WAITSET, .target = other });
        bool got = false;
        uint64_t key = 0;
        qk_ipc_call(&e.ipc, 0, 1, 1, QK_NO_GIFT);
        if (qk_ipc_watch(&e.ipc, 1, 2, 1, 6, true) != QK_IPC_OK || qk_ipc_watch(&e.ipc, 1, 3, 1, 7, true) != QK_IPC_BUSY ||
            qk_ipc_wait(&e.ipc, 1, 2, 0, &got, &key) != QK_IPC_OK || !got || key != 6) {
            *why = "a watch for calls missed one waiting, or a source took two watchers";
            return false;
        }
        // Unwatching frees the source for another watcher.
        if (qk_ipc_unwatch(&e.ipc, 1, 2, 6) != QK_IPC_OK || qk_ipc_watch(&e.ipc, 1, 3, 1, 7, true) != QK_IPC_OK) {
            *why = "an unwatched source stayed taken";
            return false;
        }
    }
    // An endpoint has one server capability, and none means no calls.
    {
        Env e = {};
        env_init(&e);
        QkHandle ep2 = {};
        qk_ipc_new_endpoint(&e.ipc, &ep2);
        qk_ipc_grant_client(&e.ipc, 0, 3, ep2, 0);
        if (qk_ipc_call(&e.ipc, 0, 3, 1, QK_NO_GIFT) != QK_IPC_GONE || qk_ipc_grant_server(&e.ipc, 2, 2, e.ep)) {
            *why = "an endpoint took a call with no server, or a second server";
            return false;
        }
    }
    // An endpoint ending takes its watches with it.
    {
        Env e = {};
        env_init(&e);
        qk_ipc_watch(&e.ipc, 1, 2, 1, 6, true);
        qk_ipc_call(&e.ipc, 0, 1, 1, QK_NO_GIFT);
        qk_ipc_close_cap(&e.ipc, 1, 1);
        QkObject *wso = qk_obj_deref(&e.ipc, e.ws);
        if (wso->ws.ready_len != 0 || wso->ws.members[0].kind != QK_WATCH_NONE) {
            *why = "a WaitSet kept watching an endpoint that ended";
            return false;
        }
    }
    // A caller dying in the queue leaves it whole for those before and after.
    {
        Env e = {};
        env_init(&e);
        qk_ipc_call(&e.ipc, 0, 1, 1, QK_NO_GIFT);
        qk_ipc_call(&e.ipc, 2, 1, 2, QK_NO_GIFT);
        e.doms.domains[2].life = QK_LIFE_DYING;
        while (qk_ipc_reap(&e.ipc, nullptr)) {}
        QkHandle again = {};
        qk_domains_create(&e.doms, 0, 1, &again);
        qk_ipc_grant_client(&e.ipc, 2, 1, e.ep, 0);
        qk_ipc_call(&e.ipc, 2, 1, 3, QK_NO_GIFT);
        uint16_t from = 9;
        uint64_t arg = 0;
        bool first = qk_ipc_try_recv(&e.ipc, 1, 1, &from, &arg, nullptr) == QK_IPC_OK && from == 0 && arg == 1;
        qk_ipc_reply(&e.ipc, 1, 1, 0, QK_NO_GIFT);
        bool second = qk_ipc_try_recv(&e.ipc, 1, 1, &from, &arg, nullptr) == QK_IPC_OK && from == 2 && arg == 3;
        qk_ipc_reply(&e.ipc, 1, 1, 0, QK_NO_GIFT);
        if (!first || !second || qk_ipc_try_recv(&e.ipc, 1, 1, &from, &arg, nullptr) != QK_IPC_NOTHING) {
            *why = "a caller's death broke the queue";
            return false;
        }
    }
    // The same, with nobody queued after.
    {
        Env e = {};
        env_init(&e);
        qk_ipc_call(&e.ipc, 2, 1, 2, QK_NO_GIFT);
        e.doms.domains[2].life = QK_LIFE_DYING;
        while (qk_ipc_reap(&e.ipc, nullptr)) {}
        if (qk_ipc_try_recv(&e.ipc, 1, 1, nullptr, nullptr, nullptr) != QK_IPC_NOTHING) {
            *why = "a dead caller's call was delivered";
            return false;
        }
    }
    // A slot at its last generation is never given out again.
    {
        Env e = {};
        env_init(&e);
        for (size_t i = 0; i < e.ipc.cap_objs; ++i) {
            if (e.ipc.objs[i].kind == QK_OBJ_FREE) e.ipc.objs[i].gen = QK_GEN_LAST;
        }
        if (qk_obj_alloc(&e.ipc, QK_OBJ_SIGNAL, nullptr)) {
            *why = "a retired object slot was reused";
            return false;
        }
    }
    // A freed object's slot is used again, and what pointed at the old one doesn't
    // reach the new. The search never makes an object, so only this sees it.
    {
        Env e = {};
        env_init(&e);
        qk_ipc_close_cap(&e.ipc, 1, 1);
        QkHandle next = {};
        if (!qk_ipc_new_endpoint(&e.ipc, &next) || next.index != e.ep.index ||
            !qk_ipc_grant_server(&e.ipc, 1, 1, next) ||
            qk_ipc_call(&e.ipc, 0, 1, 1, QK_NO_GIFT) != QK_IPC_GONE) {
            *why = "an old client capability reached a new endpoint";
            return false;
        }
    }
    // Domain numbers out of range are refused, not used as indices.
    {
        Env e = {};
        env_init(&e);
        if (qk_ipc_drop_reply(&e.ipc, 64, 1) != QK_IPC_DEAD || qk_ipc_call_returned(&e.ipc, 64, nullptr, nullptr, nullptr) != QK_IPC_DEAD ||
            qk_ipc_wait_resume(&e.ipc, 64, nullptr, nullptr) != QK_IPC_DEAD || qk_ipc_wait_timeout(&e.ipc, 64) != QK_IPC_DEAD) {
            *why = "an out-of-range domain was not refused";
            return false;
        }
    }
    return true;
}

// ===========================================================================
// The search.
//
// Every state of a small machine with the code in ipc.c in it. An inert root sits
// above three domains, which may each do anything one thread may: only an idle thread
// makes calls, and a death is a kill and then reaping until there is nothing left to
// reap, as the runtime does it.
//
// What the checker believes comes from a ledger of its own, changed only by what the
// world did: what was closed, what died, what was raised, who called whom. Where a
// property needs to know what exists, it counts the slots themselves, never the
// kernel's counters.
//
// The space is cut into shapes, each exhaustive for its own capabilities and budgets.
// They are not the product of each other: a bug that needs two of them at once is not
// found here.

static constexpr uint16_t ND = 4; // 0 is the inert root
static constexpr uint32_t NS = 4; // slot 0 is never used
static constexpr size_t NO = 4;   // objects
static constexpr uint8_t NKEY = 2;
static constexpr uint8_t NTOK = 8;
static constexpr uint64_t DEADLINE = 100;

static constexpr size_t STATE_BYTES = 320;
static constexpr size_t MAX_STATES = 2'000'000;
static constexpr size_t HT_CAP = (size_t)1 << 22;

// Garbage for fields that are dead in a given state. If the kernel ever read one, it
// would read this, and not the tidy zero a merged state would otherwise promise.
static constexpr uint8_t POISON = 0x5a;

// ---- Shapes ----------------------------------------------------------------

enum ObjSpec : uint8_t { O_NONE = 0,
                         O_EP,
                         O_SIG,
                         O_WS };
enum TokKind : uint8_t { T_NONE = 0,
                         T_CLIENT,
                         T_SERVER,
                         T_SIG,
                         T_RAISER,
                         T_WS };

typedef struct {
    uint8_t tok; // 1.. ; also the capability's badge
    uint8_t kind;
    uint8_t obj;
    uint8_t dom;
    uint8_t slot;
} Place;

typedef struct {
    const char *name;
    uint8_t objs[NO];
    Place places[NTOK];
    bool calls;
    bool gifts;
    bool waits;
    uint8_t respawns;
    uint8_t giftable; // kinds of capability that may be given, a bit for each TokKind
} Shape;

static const Shape SHAPES[] = {
    // Calls carrying capabilities both ways, and full tables.
    { .name = "gifts",
      .objs = { O_EP, O_SIG },
      .places = { { 1, T_CLIENT, 0, 1, 1 }, { 2, T_RAISER, 1, 1, 2 }, { 3, T_SERVER, 0, 2, 1 }, { 4, T_SIG, 1, 2, 2 }, { 5, T_CLIENT, 0, 3, 1 } },
      .calls = true,
      .gifts = true,
      .giftable = 1u << T_CLIENT | 1u << T_RAISER | 1u << T_SIG },
    // A reply owed to a caller that has died, with another domain in its slot.
    { .name = "reuse",
      .objs = { O_EP },
      .places = { { 1, T_CLIENT, 0, 1, 1 }, { 2, T_SERVER, 0, 2, 1 }, { 3, T_CLIENT, 0, 3, 1 } },
      .calls = true,
      .respawns = 2 },
    // The one wait: a Signal, calls arriving and the last sender going.
    { .name = "waits",
      .objs = { O_EP, O_SIG, O_WS },
      .places = { { 1, T_CLIENT, 0, 1, 1 }, { 2, T_RAISER, 1, 1, 2 }, { 3, T_SERVER, 0, 2, 1 }, { 4, T_WS, 2, 2, 2 }, { 5, T_SIG, 1, 2, 3 }, { 6, T_CLIENT, 0, 3, 1 } },
      .calls = true,
      .waits = true },
    // Server and WaitSet capabilities that move, between two endpoints.
    { .name = "moves",
      .objs = { O_EP, O_EP, O_WS },
      .places = { { 1, T_CLIENT, 0, 1, 1 }, { 2, T_SERVER, 1, 1, 2 }, { 3, T_SERVER, 0, 2, 1 }, { 4, T_WS, 2, 2, 2 }, { 5, T_CLIENT, 1, 3, 1 } },
      .calls = true,
      .gifts = true,
      .waits = true,
      .giftable = 1u << T_SERVER | 1u << T_WS },
};
static constexpr size_t NSHAPE = sizeof(SHAPES) / sizeof(SHAPES[0]);

// ---- The machine and the ledger --------------------------------------------

typedef struct {
    uint8_t kind; // QkWatchKind, 0 = not watched
    uint8_t src;  // object index
    bool owed;    // something happened that hasn't been delivered
} Bind;

typedef struct {
    bool gone[NTOK + 1];
    uint8_t calling[ND];  // endpoint object + 1
    bool replied[ND];     // an answer was given
    bool refused[ND];     // the call was dropped, or its endpoint ended
    uint8_t gift[ND];     // token given with a call not yet received
    uint8_t q[NO][ND];    // callers waiting, in order of arrival
    uint8_t qn[NO];
    uint8_t taken[NO];    // caller of the received call, or TAKEN_DEAD
    bool none_left[NO];   // the moment no client capability is left has passed
    Bind bind[NKEY];      // the one WaitSet's members, by key
    uint8_t respawns;
} Ledger;

static constexpr uint8_t TAKEN_DEAD = 0xff;

typedef struct {
    QkDomainTable doms;
    QkIpc ipc;
    Ledger led;
} Machine;

typedef struct {
    uint8_t b[STATE_BYTES];
} Packed;

// The pack covers what ipc.c can reach in a machine this size. A new field changes a
// size here and stops the build until the pack and the sizes are brought up to date.
static_assert(sizeof(QkDomain) == 1560, "QkDomain changed: update pack()");
static_assert(sizeof(QkObject) == 408, "QkObject changed: update pack()");
static_assert(sizeof(QkIpc) == 30360, "QkIpc changed: update pack()");

typedef struct {
    uint8_t *p;
    size_t n;
    bool writing;
    bool overflow; // a value the packed form can't hold
} Io;

static uint8_t io_byte(Io *io, uint64_t v, bool live) {
    if (io->n >= STATE_BYTES) {
        io->overflow = true;
        return 0;
    }
    if (io->writing) {
        if (live && v > 0xff) io->overflow = true;
        io->p[io->n++] = live ? (uint8_t)v : 0;
        return 0;
    }
    return io->p[io->n++];
}

// A field that is read back exactly. When it's dead, reading gives `dead` instead.
#define F(field, live, dead) \
    do { \
        bool live_ = (live); \
        uint8_t v_ = io_byte(io, (uint64_t)(field), live_); \
        if (!io->writing) (field) = live_ ? (typeof(field))v_ : (typeof(field))(dead); \
    } while (0)

// The same for a field with a "none" value too wide for a byte, packed as 0xff.
#define N(field, none, live, dead) \
    do { \
        bool live_ = (live); \
        uint8_t v_ = io_byte(io, (field) == (none) ? 0xffu : (uint64_t)(field), live_); \
        if (!io->writing) (field) = !live_ ? (typeof(field))(dead) : v_ == 0xff ? (typeof(field))(none) \
                                                                                : (typeof(field))v_; \
    } while (0)

static void io_handle(Io *io, QkHandle *h, bool live) {
    N(h->index, UINT16_MAX, live, POISON);
    F(h->gen, live, POISON);
}

static void io_ref(Io *io, QkWatchRef *r) {
    F(r->on, true, 0);
    F(r->member, r->on, POISON);
    io_handle(io, &r->ws, r->on);
}

static void io_msg(Io *io, QkCallMsg *m, bool live) {
    F(m->active, live, 0);
    bool on = live && m->active;
    F(m->from, on, POISON);
    F(m->gen, on, POISON);
    F(m->arg, on, POISON);
    F(m->has_gift, on, 0);
    N(m->gift_slot, QK_NO_GIFT, on && m->has_gift, POISON);
}

// Set by the self-test: leaves one field out, so the audit can be seen to fail.
static bool g_omit_noticed;

static void transfer(Io *io, Machine *m) {
    QkIpc *k = &m->ipc;
    for (uint16_t d = 0; d < ND; ++d) {
        QkDomain *x = &m->doms.domains[d];
        F(x->life, true, 0);
        F(x->generation, true, 0);
        F(x->reserved_slots, true, 0);
        for (uint32_t s = 0; s < NS; ++s) {
            QkCap *c = &x->caps[s];
            F(c->kind, true, 0);
            bool on = c->kind != QK_CAP_NONE;
            F(c->in_flight, on, 0);
            io_handle(io, &c->target, on);
            // An empty slot is all zero, as the kernel leaves it.
            if (!io->writing && !on) c->target = (QkHandle){};
            F(c->badge, on, 0);
        }
        F(k->thr[d], true, 0);
        bool answered = k->thr[d] == QK_THR_ANSWERED_OK || k->thr[d] == QK_THR_ANSWERED_GONE;
        bool asleep = k->thr[d] == QK_THR_PARKED || k->thr[d] == QK_THR_WOKEN;
        N(k->thr_val[d], QK_REFUSED, answered, POISON);
        N(k->thr_gift_slot[d], QK_NO_GIFT, answered, POISON);
        io_handle(io, &k->thr_waitset[d], asleep);
        if (!io->writing) k->thr_deadline[d] = POISON; // ipc.c never reads it
        io_msg(io, &k->call[d], true);
        bool queued = k->call[d].active;
        io_handle(io, &k->call_ep[d], queued);
        N(k->q_next[d], QK_NO_DOM, queued, POISON);
        N(k->q_prev[d], QK_NO_DOM, queued, POISON);
        F(k->swept[d], true, 0);
    }
    for (size_t i = 0; i < NO; ++i) {
        QkObject *o = &k->objs[i];
        F(o->kind, true, 0);
        F(o->gen, true, 0);
        switch (o->kind) {
        case QK_OBJ_ENDPOINT:
            F(o->ep.has_server, true, 0);
            F(o->ep.senders, true, 0);
            if (!g_omit_noticed) F(o->ep.noticed_no_senders, true, 0);
            io_msg(io, &o->ep.active, true);
            N(o->ep.q_head, QK_NO_DOM, true, 0);
            N(o->ep.q_tail, QK_NO_DOM, true, 0);
            io_ref(io, &o->ep.on_call);
            io_ref(io, &o->ep.on_no_senders);
            break;
        case QK_OBJ_SIGNAL:
            io_ref(io, &o->sig.on_raise);
            break;
        case QK_OBJ_WAITSET:
            N(o->ws.waiter, QK_NO_DOM, true, 0);
            // Two keys, so two members and two ready entries. state_check() refuses
            // anything beyond them before a state is packed.
            for (size_t j = 0; j < NKEY; ++j) {
                QkWsMember *mem = &o->ws.members[j];
                F(mem->kind, true, 0);
                bool on = mem->kind != QK_WATCH_NONE;
                io_handle(io, &mem->source, on);
                F(mem->key, on, POISON);
                F(mem->queued, on, 0);
            }
            F(o->ws.ready_len, true, 0);
            for (size_t j = 0; j < NKEY; ++j) F(o->ws.ready[j], j < o->ws.ready_len, POISON);
            break;
        case QK_OBJ_FREE:
            // As qk_obj_free() leaves it. A live object's fields are each written
            // above, so one left out keeps whatever the machine had, and the audit
            // sees it.
            if (!io->writing) *o = (QkObject){ .kind = QK_OBJ_FREE, .gen = o->gen };
            break;
        }
    }
    Ledger *l = &m->led;
    for (uint8_t t = 1; t <= NTOK; ++t) F(l->gone[t], true, 0);
    for (uint16_t d = 0; d < ND; ++d) {
        F(l->calling[d], true, 0);
        F(l->replied[d], true, 0);
        F(l->refused[d], true, 0);
        F(l->gift[d], true, 0);
    }
    for (size_t i = 0; i < NO; ++i) {
        F(l->qn[i], true, 0);
        for (size_t j = 0; j < ND; ++j) F(l->q[i][j], j < l->qn[i], 0);
        F(l->taken[i], true, 0);
        F(l->none_left[i], true, 0);
    }
    for (size_t j = 0; j < NKEY; ++j) {
        F(l->bind[j].kind, true, 0);
        F(l->bind[j].src, l->bind[j].kind != 0, 0);
        F(l->bind[j].owed, l->bind[j].kind != 0, 0);
    }
    F(l->respawns, true, 0);
}

static bool pack(Machine *m, Packed *out) {
    *out = (Packed){};
    Io io = { .p = out->b, .writing = true };
    transfer(&io, m);
    return !io.overflow;
}

// `m` must have come from build(): only what a machine this size can reach is written.
static void restore(const Packed *s, Machine *m) {
    Packed copy = *s;
    Io io = { .p = copy.b };
    transfer(&io, m);
}

static void build(const Shape *sh, Machine *m) {
    memset(m, 0, sizeof(*m));
    qk_domains_init(&m->doms, ND, 0, 0);
    for (uint16_t d = 1; d < ND; ++d) qk_domains_create(&m->doms, 0, 0, nullptr);
    qk_ipc_init(&m->ipc, &m->doms, NO, NS);
    QkHandle h[NO] = {};
    for (size_t i = 0; i < NO; ++i) {
        switch ((enum ObjSpec)sh->objs[i]) {
        case O_EP: qk_ipc_new_endpoint(&m->ipc, &h[i]); break;
        case O_SIG: qk_ipc_new_signal(&m->ipc, &h[i]); break;
        case O_WS: qk_ipc_new_waitset(&m->ipc, &h[i]); break;
        case O_NONE: break;
        }
    }
    for (size_t i = 0; i < NTOK; ++i) {
        const Place *p = &sh->places[i];
        switch ((enum TokKind)p->kind) {
        case T_CLIENT: qk_ipc_grant_client(&m->ipc, p->dom, p->slot, h[p->obj], p->tok); break;
        case T_SERVER:
            qk_ipc_grant_server(&m->ipc, p->dom, p->slot, h[p->obj]);
            m->doms.domains[p->dom].caps[p->slot].badge = p->tok;
            break;
        case T_SIG: qk_domain_grant(&m->doms, p->dom, p->slot, (QkCap){ .kind = QK_CAP_SIGNAL, .target = h[p->obj], .badge = p->tok }); break;
        case T_RAISER: qk_domain_grant(&m->doms, p->dom, p->slot, (QkCap){ .kind = QK_CAP_RAISER, .target = h[p->obj], .badge = p->tok }); break;
        case T_WS: qk_domain_grant(&m->doms, p->dom, p->slot, (QkCap){ .kind = QK_CAP_WAITSET, .target = h[p->obj], .badge = p->tok }); break;
        case T_NONE: break;
        }
    }
}

// Losslessness, checked on whole structs: a clean machine restored from the packed
// state must be the machine that was packed, once that one's dead fields hold what a
// restore would put there. This finds a field the pack never reaches. A field wrongly
// called dead is the poison's to find.
static bool audit(const Shape *sh, const Machine *live, const Packed *s, Machine *scrubbed, Machine *fresh) {
    memcpy(scrubbed, live, sizeof(*live));
    restore(s, scrubbed);
    build(sh, fresh);
    restore(s, fresh);
    // The two restores agree by construction wherever the pack reaches. What can
    // differ is what it doesn't reach.
    scrubbed->ipc.doms = fresh->ipc.doms = nullptr;
    if (memcmp(&scrubbed->doms, &fresh->doms, sizeof(fresh->doms)) != 0) return false;
    if (memcmp(&scrubbed->ipc, &fresh->ipc, sizeof(fresh->ipc)) != 0) return false;
    // And every live field must have survived: pack the original and the copy.
    Packed again = {};
    fresh->ipc.doms = &fresh->doms;
    return pack(fresh, &again) && memcmp(&again, s, sizeof(*s)) == 0;
}

// ---- Counting what is really there -----------------------------------------

static const Place *place_of(const Shape *sh, uint64_t tok) {
    for (size_t i = 0; i < NTOK; ++i) {
        if (sh->places[i].kind != T_NONE && sh->places[i].tok == tok) return &sh->places[i];
    }
    return nullptr;
}

static bool token_gone_for(const Shape *sh, const Ledger *l, uint8_t kind, size_t obj) {
    for (size_t i = 0; i < NTOK; ++i) {
        const Place *p = &sh->places[i];
        if (p->kind == kind && p->obj == obj) return l->gone[p->tok];
    }
    return false;
}

// The capability that stands for an object: when it goes, the object does.
static uint8_t standing_kind(uint8_t spec) {
    return spec == O_EP ? T_SERVER : spec == O_SIG ? T_SIG
                                                   : T_WS;
}

static bool obj_gone(const Shape *sh, const Ledger *l, size_t obj) {
    return token_gone_for(sh, l, standing_kind(sh->objs[obj]), obj);
}

static uint32_t clients_left(const Shape *sh, const Ledger *l, size_t obj) {
    uint32_t n = 0;
    for (size_t i = 0; i < NTOK; ++i) {
        const Place *p = &sh->places[i];
        if (p->kind == T_CLIENT && p->obj == obj && !l->gone[p->tok]) ++n;
    }
    return n;
}

// Brings the ledger up to date after capabilities have gone from the world.
static void ledger_settle(const Shape *sh, Ledger *l) {
    for (size_t i = 0; i < NO; ++i) {
        if (sh->objs[i] != O_EP || !obj_gone(sh, l, i)) continue;
        for (size_t j = 0; j < l->qn[i]; ++j) {
            l->refused[l->q[i][j]] = true;
            l->gift[l->q[i][j]] = 0;
        }
        if (l->taken[i] != 0 && l->taken[i] != TAKEN_DEAD) l->refused[l->taken[i]] = true;
        l->qn[i] = 0;
        l->taken[i] = 0;
        l->none_left[i] = false;
    }
    for (size_t k = 0; k < NKEY; ++k) {
        if (l->bind[k].kind == 0) continue;
        bool set_gone = false;
        for (size_t i = 0; i < NO; ++i) set_gone |= sh->objs[i] == O_WS && obj_gone(sh, l, i);
        if (set_gone || obj_gone(sh, l, l->bind[k].src)) l->bind[k] = (Bind){};
    }
    for (size_t i = 0; i < NO; ++i) {
        if (sh->objs[i] != O_EP || obj_gone(sh, l, i) || l->none_left[i] || clients_left(sh, l, i) != 0) continue;
        l->none_left[i] = true;
        for (size_t k = 0; k < NKEY; ++k) {
            if (l->bind[k].kind == QK_WATCH_NO_SENDERS && l->bind[k].src == i) l->bind[k].owed = true;
        }
    }
}

static void ledger_owe(Ledger *l, uint8_t kind, size_t src) {
    for (size_t k = 0; k < NKEY; ++k) {
        if (l->bind[k].kind == kind && l->bind[k].src == src) l->bind[k].owed = true;
    }
}

// ---- Properties of a state -------------------------------------------------

static const char *state_check(const Shape *sh, const Machine *m) {
    const QkIpc *k = &m->ipc;
    const Ledger *l = &m->led;

    // Every capability is in exactly one place, until the world destroyed it.
    uint8_t count[NTOK + 1] = {};
    for (uint16_t d = 0; d < ND; ++d) {
        for (uint32_t s = 0; s < NS; ++s) {
            const QkCap *c = &m->doms.domains[d].caps[s];
            if (c->kind == QK_CAP_NONE) continue;
            const Place *p = place_of(sh, c->badge);
            if (!p) return "a capability nobody made";
            static const enum QkCapKind KIND[] = { QK_CAP_NONE, QK_CAP_ENDPOINT_CLIENT, QK_CAP_ENDPOINT_SERVER, QK_CAP_SIGNAL, QK_CAP_RAISER, QK_CAP_WAITSET };
            if (c->kind != KIND[p->kind] || c->target.index != p->obj || c->target.gen != 1) return "a capability changed";
            ++count[p->tok];
            // Marked in flight exactly while it's the gift of a call not yet received.
            if (c->in_flight != (l->gift[d] == p->tok)) return "a capability's in-flight mark is wrong";
        }
    }
    for (size_t i = 0; i < NTOK; ++i) {
        const Place *p = &sh->places[i];
        if (p->kind == T_NONE) continue;
        if (count[p->tok] > 1) return "a capability exists twice";
        if (count[p->tok] == 0 && !l->gone[p->tok]) return "a capability was lost";
        if (count[p->tok] == 1 && l->gone[p->tok]) return "a destroyed capability still exists";
    }

    // An object lasts exactly as long as the capability that stands for it.
    for (size_t i = 0; i < NO; ++i) {
        if (sh->objs[i] == O_NONE) continue;
        bool live = k->objs[i].kind != QK_OBJ_FREE;
        if (live && obj_gone(sh, l, i)) return "an object outlived its capability";
        if (!live && !obj_gone(sh, l, i)) return "an object ended while its capability lives";
    }

    // Threads, calls and the slots reserved for replies.
    for (uint16_t d = 1; d < ND; ++d) {
        const QkDomain *x = &m->doms.domains[d];
        enum QkThreadState t = k->thr[d];
        if (x->life == QK_LIFE_DYING) return "a death was left unfinished";
        uint32_t empty = 0;
        for (uint32_t s = 1; s < NS; ++s) empty += x->caps[s].kind == QK_CAP_NONE;
        if (x->reserved_slots != (t == QK_THR_CALLING ? 1 : 0)) return "the reserved slots don't match the calls out";
        if (x->reserved_slots > empty) return "a reserved slot was filled";
        if (x->life != QK_LIFE_ALIVE) {
            if (t != QK_THR_IDLE || k->call[d].active) return "a dead domain still has a thread or a call";
            continue;
        }
        if (t == QK_THR_CALLING) {
            if (l->calling[d] == 0) return "a thread is calling that made no call";
            size_t e = (size_t)l->calling[d] - 1;
            const QkObject *o = &k->objs[e];
            bool queued = k->call[d].active;
            bool taken = o->kind == QK_OBJ_ENDPOINT && o->ep.active.active && o->ep.active.from == d && o->ep.active.gen == x->generation;
            if (o->kind != QK_OBJ_ENDPOINT || queued == taken) return "a caller is blocked with nobody to answer it";
        }
        if (t == QK_THR_ANSWERED_OK || t == QK_THR_ANSWERED_GONE) {
            if (l->calling[d] == 0) return "an answer reached a thread that didn't call";
            if (t == QK_THR_ANSWERED_OK && !l->replied[d]) return "a call succeeded that nobody replied to";
            if (t == QK_THR_ANSWERED_GONE && !l->refused[d]) return "a call failed with its server still there";
            if (t == QK_THR_ANSWERED_OK && k->thr_val[d] != 40u + d) return "a caller got somebody else's answer";
        }
        if ((t == QK_THR_IDLE) && l->calling[d] != 0) return "a call ended without an answer";
    }

    // The queue holds who is waiting, in the order they came, linked both ways.
    for (size_t i = 0; i < NO; ++i) {
        const QkObject *o = &k->objs[i];
        if (o->kind != QK_OBJ_ENDPOINT) continue;
        uint16_t at = o->ep.q_head, before = QK_NO_DOM;
        for (size_t j = 0; j < l->qn[i]; ++j) {
            if (at != l->q[i][j]) return "the queue isn't the callers in order of arrival";
            if (!k->call[at].active || k->call_ep[at].index != i || k->q_prev[at] != before) return "a queue link is wrong";
            before = at;
            at = k->q_next[at];
        }
        if (at != QK_NO_DOM || o->ep.q_tail != before) return "the queue holds somebody who isn't waiting";
        uint8_t t = l->taken[i];
        if (o->ep.active.active != (t != 0)) return "the received call and the ledger disagree";
        if (t != 0 && t != TAKEN_DEAD && o->ep.active.from != t) return "the wrong call was received";

        // The notice fires exactly when the last client capability has gone.
        uint32_t clients = 0;
        for (uint16_t d = 0; d < ND; ++d) {
            for (uint32_t s = 0; s < NS; ++s) {
                const QkCap *c = &m->doms.domains[d].caps[s];
                clients += c->kind == QK_CAP_ENDPOINT_CLIENT && c->target.index == i;
            }
        }
        if (o->ep.noticed_no_senders && clients > 0) return "no-senders fired with a sender alive";
        if (!o->ep.noticed_no_senders && clients == 0) return "every sender has gone and nobody was told";
        if (o->ep.senders != clients) return "senders are miscounted";
    }

    // The one wait.
    for (size_t i = 0; i < NO; ++i) {
        const QkObject *o = &k->objs[i];
        if (o->kind != QK_OBJ_WAITSET) continue;
        const QkWaitSetObj *ws = &o->ws;
        if (ws->ready_len > NKEY) return "the ready queue outgrew its members";
        for (size_t j = NKEY; j < QK_WS_MAX_MEMBERS; ++j) {
            if (ws->members[j].kind != QK_WATCH_NONE) return "more members than keys";
        }
        bool ready[NKEY] = {};
        for (size_t j = 0; j < ws->ready_len; ++j) {
            uint64_t key = ws->ready[j];
            if (key >= NKEY || l->bind[key].kind == 0) return "a removed member's key is ready";
            if (ready[key]) return "a key is ready twice";
            ready[key] = true;
        }
        for (uint8_t key = 0; key < NKEY; ++key) {
            const Bind *b = &l->bind[key];
            size_t found = 0;
            for (size_t j = 0; j < NKEY; ++j) {
                const QkWsMember *mem = &ws->members[j];
                if (mem->kind == QK_WATCH_NONE || mem->key != key) continue;
                ++found;
                if ((uint8_t)mem->kind != b->kind || mem->source.index != b->src) return "a member watches the wrong thing";
                const QkObject *src = &k->objs[b->src];
                const QkWatchRef *r = mem->kind == QK_WATCH_SIGNAL          ? &src->sig.on_raise
                                      : mem->kind == QK_WATCH_ENDPOINT_CALL ? &src->ep.on_call
                                                                            : &src->ep.on_no_senders;
                if (!r->on || r->member != j || r->ws.index != i) return "a source doesn't point back at its watcher";
                if (mem->queued != ready[key]) return "a member's queued mark is wrong";
            }
            if (found != (b->kind != 0 ? 1u : 0u)) return "the members aren't what was watched";
            if (b->kind != 0 && b->owed && !ready[key]) return "something happened that will never be delivered";
            if (ready[key] && !b->owed) return "a key is ready with nothing to report";
        }
        uint16_t w = ws->waiter;
        if (w != QK_NO_DOM && ((k->thr[w] != QK_THR_PARKED && k->thr[w] != QK_THR_WOKEN) || k->thr_waitset[w].index != i)) {
            return "a WaitSet remembers a sleeper that isn't there";
        }
        for (uint16_t d = 1; d < ND; ++d) {
            bool asleep = k->thr[d] == QK_THR_PARKED || k->thr[d] == QK_THR_WOKEN;
            if (!asleep || k->thr_waitset[d].index != i) continue;
            if (ws->waiter != d) return "a sleeper its WaitSet doesn't know";
            if (k->thr[d] == QK_THR_PARKED && ws->ready_len > 0) return "a waiter sleeps through something ready";
        }
    }
    // A source points at a watcher only while one watches it.
    for (size_t i = 0; i < NO; ++i) {
        const QkObject *o = &k->objs[i];
        const QkWatchRef *refs[2] = {};
        uint8_t kinds[2] = {};
        if (o->kind == QK_OBJ_SIGNAL) {
            refs[0] = &o->sig.on_raise;
            kinds[0] = QK_WATCH_SIGNAL;
        } else if (o->kind == QK_OBJ_ENDPOINT) {
            refs[0] = &o->ep.on_call;
            kinds[0] = QK_WATCH_ENDPOINT_CALL;
            refs[1] = &o->ep.on_no_senders;
            kinds[1] = QK_WATCH_NO_SENDERS;
        }
        for (size_t r = 0; r < 2; ++r) {
            if (!refs[r] || !refs[r]->on) continue;
            bool known = false;
            for (size_t key = 0; key < NKEY; ++key) known |= l->bind[key].kind == kinds[r] && l->bind[key].src == i;
            if (!known) return "a source points at a watcher that isn't watching";
        }
    }
    return nullptr;
}

// ---- Actions ---------------------------------------------------------------

enum Op : uint8_t { A_CALL,
                    A_RECV,
                    A_REPLY,
                    A_DROP,
                    A_RETURNED,
                    A_CLOSE,
                    A_DIE,
                    A_RESPAWN,
                    A_WATCH,
                    A_UNWATCH,
                    A_RAISE,
                    A_WAIT,
                    A_RESUME,
                    A_TIMEOUT,
                    A_COUNT };

static const char *const OP_NAME[A_COUNT] = { "call", "try_recv", "reply", "drop_reply", "call_returned", "close", "die", "respawn",
                                              "watch", "unwatch", "raise", "wait", "wait_resume", "wait_timeout" };

static constexpr uint8_t NOG = 0xff; // no gift

typedef struct {
    uint8_t op, d, a, b, c;
} Act;

static uint32_t gift_of(uint8_t g) { return g == NOG ? QK_NO_GIFT : g; }

static size_t actions(const Shape *sh, Act *out) {
    size_t n = 0;
    for (uint8_t d = 1; d < ND; ++d) {
        out[n++] = (Act){ A_DIE, d, 0, 0, 0 };
        if (sh->calls) {
            out[n++] = (Act){ A_RETURNED, d, 0, 0, 0 };
        }
        if (sh->waits) {
            out[n++] = (Act){ A_RESUME, d, 0, 0, 0 };
            out[n++] = (Act){ A_TIMEOUT, d, 0, 0, 0 };
        }
        for (uint8_t s = 1; s < NS; ++s) {
            out[n++] = (Act){ A_CLOSE, d, s, 0, 0 };
            if (sh->calls) {
                out[n++] = (Act){ A_CALL, d, s, NOG, 0 };
                out[n++] = (Act){ A_RECV, d, s, 0, 0 };
                out[n++] = (Act){ A_REPLY, d, s, NOG, 0 };
                out[n++] = (Act){ A_DROP, d, s, 0, 0 };
            }
            if (sh->gifts) {
                for (uint8_t g = 1; g < NS; ++g) {
                    out[n++] = (Act){ A_CALL, d, s, g, 0 };
                    out[n++] = (Act){ A_REPLY, d, s, g, 0 };
                }
            }
            if (sh->waits) {
                out[n++] = (Act){ A_RAISE, d, s, 0, 0 };
                out[n++] = (Act){ A_WAIT, d, s, 0, 0 };
                for (uint8_t key = 0; key < NKEY; ++key) {
                    out[n++] = (Act){ A_UNWATCH, d, s, key, 0 };
                    for (uint8_t src = 1; src < NS; ++src) {
                        out[n++] = (Act){ A_WATCH, d, s, (uint8_t)(src * 2), key };
                        out[n++] = (Act){ A_WATCH, d, s, (uint8_t)(src * 2 + 1), key };
                    }
                }
            }
        }
    }
    if (sh->respawns > 0) out[n++] = (Act){ A_RESPAWN, 0, 0, 0, 0 };
    return n;
}

static const char *delivered(Ledger *l, uint64_t key) {
    if (key >= NKEY || l->bind[key].kind == 0) return "a removed member's key was delivered";
    if (!l->bind[key].owed) return "a key was delivered with nothing to report";
    l->bind[key].owed = false;
    return nullptr;
}

typedef struct {
    bool done;          // the world changed, or should have
    bool refused;       // the kernel was asked, and said no
    const char *broken; // a property of this step that didn't hold
} Step;

static uint32_t empty_slots(const Machine *m, uint16_t d) {
    uint32_t n = 0;
    for (uint32_t s = 1; s < NS; ++s) n += m->doms.domains[d].caps[s].kind == QK_CAP_NONE;
    return n;
}

// An empty slot may always be offered: that refusal is part of what is checked.
static bool may_give(const Shape *sh, const QkDomain *x, uint8_t slot) {
    if (slot == NOG || x->caps[slot].kind == QK_CAP_NONE) return true;
    const Place *p = place_of(sh, x->caps[slot].badge);
    return p && (sh->giftable & (1u << p->kind)) != 0;
}

// Does one thing to the machine, and writes down in the ledger what the world did.
static Step step(const Shape *sh, Machine *m, Act a) {
    QkIpc *k = &m->ipc;
    Ledger *l = &m->led;
    uint16_t d = a.d;
    const QkDomain *x = &m->doms.domains[d];
    bool alive = x->life == QK_LIFE_ALIVE;
    enum QkThreadState t = k->thr[d];
    bool runs = alive && t == QK_THR_IDLE; // only a running thread makes calls
    QkCap cap = a.a < NS ? x->caps[a.a] : (QkCap){};
    size_t obj = cap.kind == QK_CAP_NONE ? 0 : cap.target.index;

    switch ((enum Op)a.op) {
    case A_CALL: {
        if (!runs || !may_give(sh, x, a.b)) break;
        QkCap gift = a.b == NOG ? (QkCap){} : x->caps[a.b];
        bool should = cap.kind == QK_CAP_ENDPOINT_CLIENT && !obj_gone(sh, l, obj) && (a.b == NOG || gift.kind != QK_CAP_NONE) && empty_slots(m, d) > 0;
        // The argument names the caller, so an answer can be traced to it.
        enum QkIpcErr e = qk_ipc_call(k, d, a.a, 10u + d, gift_of(a.b));
        if (e != QK_IPC_OK) return (Step){ false, true, should ? "a call that should have gone through was refused" : nullptr };
        if (!should) return (Step){ true, false, "a call that should have been refused went through" };
        l->calling[d] = (uint8_t)(obj + 1);
        l->replied[d] = l->refused[d] = false;
        l->gift[d] = (uint8_t)gift.badge;
        l->q[obj][l->qn[obj]++] = (uint8_t)d;
        ledger_owe(l, QK_WATCH_ENDPOINT_CALL, obj);
        return (Step){ true, false, nullptr };
    }
    case A_RECV: {
        if (!runs) break;
        bool serves = cap.kind == QK_CAP_ENDPOINT_SERVER;
        uint8_t head = serves && l->qn[obj] > 0 ? l->q[obj][0] : 0;
        bool should = head != 0 && l->taken[obj] == 0 && (l->gift[head] == 0 || empty_slots(m, d) > 0);
        uint16_t from = 0;
        uint64_t arg = 0;
        uint32_t at = QK_NO_GIFT;
        enum QkIpcErr e = qk_ipc_try_recv(k, d, a.a, &from, &arg, &at);
        if (e != QK_IPC_OK) return (Step){ false, true, should ? "a waiting call could not be received" : nullptr };
        if (!should) return (Step){ true, false, "a call was received that shouldn't have been" };
        if (from != head) return (Step){ true, false, "calls were not received first come, first served" };
        if (arg != 10u + head) return (Step){ true, false, "a call arrived with another's argument" };
        uint8_t tok = l->gift[head];
        if (tok == 0 ? at != QK_NO_GIFT : at >= NS || m->doms.domains[d].caps[at].badge != tok) {
            return (Step){ true, false, "the gift received isn't the gift sent" };
        }
        l->gift[head] = 0;
        for (size_t j = 1; j < l->qn[obj]; ++j) l->q[obj][j - 1] = l->q[obj][j];
        --l->qn[obj];
        l->taken[obj] = head;
        return (Step){ true, false, nullptr };
    }
    case A_REPLY: {
        if (!runs || !may_give(sh, x, a.b)) break;
        bool serves = cap.kind == QK_CAP_ENDPOINT_SERVER;
        uint8_t to = serves ? l->taken[obj] : 0;
        QkCap gift = a.b == NOG ? (QkCap){} : x->caps[a.b];
        bool should = to != 0 && (a.b == NOG || (gift.kind != QK_CAP_NONE && !gift.in_flight));
        uint64_t val = to == 0 || to == TAKEN_DEAD ? 0 : 40u + to;
        enum QkIpcErr e = qk_ipc_reply(k, d, a.a, val, gift_of(a.b));
        if (e != QK_IPC_OK && e != QK_IPC_STALE) return (Step){ false, true, should ? "a reply was refused" : nullptr };
        if (!should) return (Step){ true, false, "a reply went through that should have been refused" };
        l->taken[obj] = 0;
        if (to == TAKEN_DEAD) return (Step){ true, false, e == QK_IPC_STALE ? nullptr : "a reply reached whoever took a dead caller's place" };
        if (e == QK_IPC_STALE) return (Step){ true, false, "a reply to a living caller was called stale" };
        l->replied[to] = true;
        if (a.b != NOG) {
            uint32_t at = k->thr_gift_slot[to];
            if (at >= NS || m->doms.domains[to].caps[at].badge != gift.badge) return (Step){ true, false, "the reply's gift didn't reach the caller" };
        } else if (k->thr_gift_slot[to] != QK_NO_GIFT) {
            return (Step){ true, false, "a reply without a gift announced one" };
        }
        ledger_settle(sh, l);
        return (Step){ true, false, nullptr };
    }
    case A_DROP: {
        if (!runs) break;
        uint8_t to = cap.kind == QK_CAP_ENDPOINT_SERVER ? l->taken[obj] : 0;
        if (qk_ipc_drop_reply(k, d, a.a) != QK_IPC_OK) return (Step){ false, true, to != 0 ? "a reply could not be dropped" : nullptr };
        if (to == 0) return (Step){ true, false, "a reply was dropped that wasn't owed" };
        l->taken[obj] = 0;
        if (to != TAKEN_DEAD) l->refused[to] = true;
        return (Step){ true, false, nullptr };
    }
    case A_RETURNED: {
        if (!alive) break;
        bool should = t == QK_THR_ANSWERED_OK || t == QK_THR_ANSWERED_GONE;
        bool ok = false;
        if (qk_ipc_call_returned(k, d, &ok, nullptr, nullptr) != QK_IPC_OK) return (Step){ false, true, should ? "an answered call could not return" : nullptr };
        if (!should) return (Step){ true, false, "a call returned without an answer" };
        if (ok != (t == QK_THR_ANSWERED_OK)) return (Step){ true, false, "a call returned the wrong outcome" };
        l->calling[d] = 0;
        l->replied[d] = l->refused[d] = false;
        return (Step){ true, false, nullptr };
    }
    case A_CLOSE: {
        if (!runs) break;
        bool should = cap.kind != QK_CAP_NONE && !cap.in_flight;
        if (qk_ipc_close_cap(k, d, a.a) != QK_IPC_OK) return (Step){ false, true, should ? "a capability could not be closed" : nullptr };
        if (!should) return (Step){ true, false, "a capability in flight, or none, was closed" };
        l->gone[cap.badge] = true;
        ledger_settle(sh, l);
        return (Step){ true, false, nullptr };
    }
    case A_DIE: {
        if (!alive) break;
        for (uint32_t s = 0; s < NS; ++s) {
            if (x->caps[s].kind != QK_CAP_NONE) l->gone[x->caps[s].badge] = true;
        }
        // Its call goes with it: out of the queue, or left for the server to find stale.
        for (size_t i = 0; i < NO; ++i) {
            size_t w = 0;
            for (size_t j = 0; j < l->qn[i]; ++j) {
                if (l->q[i][j] != d) l->q[i][w++] = l->q[i][j];
            }
            l->qn[i] = (uint8_t)w;
            if (l->taken[i] == d) l->taken[i] = TAKEN_DEAD;
        }
        l->calling[d] = 0;
        l->replied[d] = l->refused[d] = false;
        l->gift[d] = 0;
        ledger_settle(sh, l);
        QkHandle h = { .index = d, .gen = x->generation };
        if (qk_domains_kill(&m->doms, h, 0) != QK_DOM_OK) return (Step){ true, false, "the root could not kill its child" };
        for (size_t i = 0; qk_ipc_reap(&m->ipc, nullptr); ++i) {
            if (i > ND) return (Step){ true, false, "reaping never ends" };
        }
        return (Step){ true, false, nullptr };
    }
    case A_RESPAWN: {
        if (l->respawns >= sh->respawns) break;
        if (qk_domains_create(&m->doms, 0, 0, nullptr) != QK_DOM_OK) return (Step){ false, true, nullptr };
        ++l->respawns;
        return (Step){ true, false, nullptr };
    }
    case A_WATCH: {
        // Only through a WaitSet: what a wrong first capability gets is one line of
        // the kernel's, and asking from every slot is most of the search's time.
        if (!runs || cap.kind != QK_CAP_WAITSET) break;
        uint32_t src_slot = a.b / 2u;
        bool calls = (a.b & 1u) != 0;
        uint8_t key = a.c;
        QkCap src = x->caps[src_slot];
        uint8_t kind = src.kind == QK_CAP_SIGNAL            ? (calls ? 0 : QK_WATCH_SIGNAL)
                       : src.kind == QK_CAP_ENDPOINT_SERVER ? (calls ? QK_WATCH_ENDPOINT_CALL : QK_WATCH_NO_SENDERS)
                                                            : 0;
        bool should = kind != 0 && l->bind[key].kind == 0;
        for (size_t j = 0; should && j < NKEY; ++j) {
            if (l->bind[j].kind == kind && l->bind[j].src == src.target.index) should = false; // one watcher
        }
        if (qk_ipc_watch(k, d, a.a, src_slot, key, calls) != QK_IPC_OK) return (Step){ false, true, should ? "a watch was refused" : nullptr };
        if (!should) return (Step){ true, false, "a watch was taken that should have been refused" };
        uint16_t o = src.target.index;
        bool already = (kind == QK_WATCH_ENDPOINT_CALL && l->qn[o] > 0) || (kind == QK_WATCH_NO_SENDERS && l->none_left[o]);
        l->bind[key] = (Bind){ .kind = kind, .src = (uint8_t)o, .owed = already };
        return (Step){ true, false, nullptr };
    }
    case A_UNWATCH: {
        if (!runs) break;
        bool should = cap.kind == QK_CAP_WAITSET && l->bind[a.b].kind != 0;
        if (qk_ipc_unwatch(k, d, a.a, a.b) != QK_IPC_OK) return (Step){ false, true, should ? "an unwatch was refused" : nullptr };
        if (!should) return (Step){ true, false, "an unwatch of nothing succeeded" };
        l->bind[a.b] = (Bind){};
        return (Step){ true, false, nullptr };
    }
    case A_RAISE: {
        if (!runs) break;
        bool is_sig = cap.kind == QK_CAP_RAISER || cap.kind == QK_CAP_SIGNAL;
        bool should = is_sig && !obj_gone(sh, l, obj);
        if (qk_ipc_raise(k, d, a.a) != QK_IPC_OK) return (Step){ false, true, should ? "a raise was refused" : nullptr };
        if (!should) return (Step){ true, false, "a raise of nothing succeeded" };
        ledger_owe(l, QK_WATCH_SIGNAL, obj);
        return (Step){ true, false, nullptr };
    }
    case A_WAIT: {
        if (!runs) break;
        bool should = cap.kind == QK_CAP_WAITSET;
        bool got = false;
        uint64_t key = 0;
        if (qk_ipc_wait(k, d, a.a, DEADLINE, &got, &key) != QK_IPC_OK) return (Step){ false, true, should ? "a wait was refused" : nullptr };
        if (!should) return (Step){ true, false, "a wait on something else succeeded" };
        if (got) return (Step){ true, false, delivered(l, key) };
        return (Step){ true, false, k->thr[d] == QK_THR_PARKED ? nullptr : "a wait neither delivered nor slept" };
    }
    case A_RESUME: {
        if (!alive) break;
        bool got = false;
        uint64_t key = 0;
        if (qk_ipc_wait_resume(k, d, &got, &key) != QK_IPC_OK) return (Step){ false, true, t == QK_THR_WOKEN ? "a woken waiter could not return" : nullptr };
        if (t != QK_THR_WOKEN) return (Step){ true, false, "a waiter returned that wasn't woken" };
        return (Step){ true, false, got ? delivered(l, key) : nullptr };
    }
    case A_TIMEOUT: {
        if (!alive) break;
        if (qk_ipc_wait_timeout(k, d) != QK_IPC_OK) return (Step){ false, true, t == QK_THR_PARKED ? "a sleeper could not time out" : nullptr };
        return (Step){ true, false, t == QK_THR_PARKED ? nullptr : "a waiter timed out that wasn't asleep" };
    }
    case A_COUNT:
        break;
    }
    return (Step){};
}

// ---- Exploring -------------------------------------------------------------

typedef struct {
    Packed *states;
    uint32_t *parent;
    Act *act;
    uint32_t *ht; // 1-based index into states, 0 = empty
    size_t count, cap;
} Seen;

static uint64_t hash_packed(const Packed *s) {
    uint64_t h = 0xcbf29ce484222325ULL;
    for (size_t i = 0; i < STATE_BYTES; i += 8) {
        uint64_t w = 0;
        memcpy(&w, s->b + i, 8);
        h = (h ^ w) * 0x100000001b3ULL;
        h ^= h >> 29;
    }
    return h;
}

static bool seen_grow(Seen *sn) {
    size_t cap = sn->cap ? sn->cap * 2 : 4096;
    Packed *states = realloc(sn->states, cap * sizeof(*states));
    if (states) sn->states = states;
    uint32_t *parent = realloc(sn->parent, cap * sizeof(*parent));
    if (parent) sn->parent = parent;
    Act *act = realloc(sn->act, cap * sizeof(*act));
    if (act) sn->act = act;
    if (!states || !parent || !act) return false;
    sn->cap = cap;
    return true;
}

// Returns false when the budget or the memory has run out. `added` says it was new.
static bool seen_insert(Seen *sn, const Packed *s, uint32_t parent, Act a, bool *added) {
    *added = false;
    size_t mask = HT_CAP - 1;
    size_t i = (size_t)hash_packed(s) & mask;
    while (sn->ht[i] != 0) {
        if (memcmp(&sn->states[sn->ht[i] - 1], s, sizeof(*s)) == 0) return true;
        i = (i + 1) & mask;
    }
    if (sn->count >= MAX_STATES) return false;
    if (sn->count == sn->cap && !seen_grow(sn)) return false;
    sn->states[sn->count] = *s;
    sn->parent[sn->count] = parent;
    sn->act[sn->count] = a;
    sn->ht[i] = (uint32_t)++sn->count;
    *added = true;
    return true;
}

static void print_act(Act a) {
    fprintf(stderr, "    %s", OP_NAME[a.op]);
    if (a.op != A_RESPAWN) fprintf(stderr, " dom %u", a.d);
    switch ((enum Op)a.op) {
    case A_CALL:
    case A_REPLY:
        fprintf(stderr, " slot %u", a.a);
        if (a.b != NOG) fprintf(stderr, " giving slot %u", a.b);
        break;
    case A_RECV:
    case A_DROP:
    case A_CLOSE:
    case A_RAISE:
    case A_WAIT: fprintf(stderr, " slot %u", a.a); break;
    case A_WATCH: fprintf(stderr, " slot %u source %u%s key %u", a.a, a.b / 2u, (a.b & 1u) ? " for calls" : "", a.c); break;
    case A_UNWATCH: fprintf(stderr, " slot %u key %u", a.a, a.b); break;
    case A_RETURNED:
    case A_DIE:
    case A_RESPAWN:
    case A_RESUME:
    case A_TIMEOUT:
    case A_COUNT: break;
    }
    fputc('\n', stderr);
}

static void print_trace(const Seen *sn, size_t at, Act last) {
    size_t n = 0;
    for (size_t i = at; i != 0; i = sn->parent[i]) ++n;
    for (size_t k = n; k > 0; --k) {
        size_t i = at;
        for (size_t up = 1; up < k; ++up) i = sn->parent[i];
        print_act(sn->act[i]);
    }
    print_act(last);
}

static bool explore(const Shape *sh, size_t *out_states) {
    static Machine m, scrubbed, fresh;
    static Act acts[1024];
    Seen sn = { .ht = calloc(HT_CAP, sizeof(uint32_t)) };
    uint64_t fired[A_COUNT] = {};
    size_t nacts = actions(sh, acts);
    const char *why = nullptr;
    size_t at = 0;
    Act last = {};

    build(sh, &m);
    Packed s0 = {};
    bool added = false;
    if (!sn.ht || !pack(&m, &s0) || !seen_insert(&sn, &s0, 0, last, &added)) why = "INCOMPLETE";
    if (!why) why = state_check(sh, &m);

    // `m` is only ever written by restore() and the kernel, from the build() above.
    for (size_t qi = 0; qi < sn.count && !why; ++qi) {
        Packed cur = sn.states[qi];
        bool dirty = true;
        for (size_t i = 0; i < nacts && !why; ++i) {
            if (dirty) restore(&cur, &m);
            Step r = step(sh, &m, acts[i]);
            dirty = r.done || r.refused;
            why = r.broken;
            if (!why && r.refused) {
                // Nothing may have moved.
                Packed same = {};
                if (!pack(&m, &same) || memcmp(&same, &cur, sizeof(cur)) != 0) why = "a refused call changed something";
                else dirty = false;
            } else if (!why && r.done) {
                why = state_check(sh, &m);
                Packed next = {};
                if (!why && !pack(&m, &next)) why = "a value outside the model's range";
                if (!why) {
                    ++fired[acts[i].op];
                    if (!seen_insert(&sn, &next, (uint32_t)qi, acts[i], &added)) why = "INCOMPLETE";
                    else if (added && (sn.count < 2000 || sn.count % 997 == 0) && !audit(sh, &m, &next, &scrubbed, &fresh)) {
                        why = "the packed state loses something";
                    }
                }
            }
            if (why) {
                at = qi;
                last = acts[i];
            }
        }
    }

    // A pass in which something never happened says nothing about it.
    bool never = false;
    if (!why) {
        bool want[A_COUNT] = { [A_DIE] = true, [A_CLOSE] = true, [A_RESPAWN] = sh->respawns > 0 };
        for (size_t i = A_CALL; i <= A_RETURNED; ++i) want[i] = sh->calls;
        for (size_t i = A_WATCH; i < A_COUNT; ++i) want[i] = sh->waits;
        want[A_RAISE] = false;
        for (size_t i = 0; i < NO; ++i) want[A_RAISE] |= sh->waits && sh->objs[i] == O_SIG;
        for (size_t i = 0; i < A_COUNT; ++i) {
            if (want[i] && fired[i] == 0) {
                fprintf(stderr, "ipc checker: %s never happened in shape %s\n", OP_NAME[i], sh->name);
                why = "an action never happened";
                never = true;
            }
        }
    }

    *out_states = sn.count;
    if (why) {
        fprintf(stderr, "ipc checker FAIL in the search, shape %s: %s (%zu states)\n", sh->name, why, sn.count);
        if (!never && strcmp(why, "INCOMPLETE") != 0 && sn.count > 0) print_trace(&sn, at, last);
    }
    free(sn.states);
    free(sn.parent);
    free(sn.act);
    free(sn.ht);
    return why == nullptr;
}

// The audit has to be able to fail: leave a field out of the pack and it must say so.
static bool audit_can_fail(void) {
    static Machine m, scrubbed, fresh;
    const Shape *sh = &SHAPES[0];
    build(sh, &m);
    Packed s = {};
    if (!pack(&m, &s) || !audit(sh, &m, &s, &scrubbed, &fresh)) return false;
    m.ipc.objs[0].ep.noticed_no_senders = true;
    g_omit_noticed = true;
    bool caught = pack(&m, &s) && !audit(sh, &m, &s, &scrubbed, &fresh);
    g_omit_noticed = false;
    return caught;
}

static bool search(void) {
    if (!audit_can_fail()) {
        fprintf(stderr, "ipc checker FAIL: the audit of the packed state can't fail\n");
        return false;
    }
    for (size_t i = 0; i < NSHAPE; ++i) {
        size_t states = 0;
        if (!explore(&SHAPES[i], &states)) return false;
        printf("ipc checker: shape %s holds (%zu states)\n", SHAPES[i].name, states);
        fflush(stdout);
    }
    return true;
}

int main(void) {
    if (!search()) return 1;
    const char *why = nullptr;
    if (!test_fixed(&why)) {
        fprintf(stderr, "ipc checker FAIL in the scripted cases: %s\n", why);
        return 1;
    }
    printf("ipc checker: clean model holds\n");
    return 0;
}
