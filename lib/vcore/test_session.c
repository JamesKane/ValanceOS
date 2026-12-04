// SPDX-License-Identifier: BSD-2-Clause
// State-space search and scripted cases for lib/vcore/session.c.
//
// Two sessions, a client and a service, share one cell in each direction. The
// search lets both do everything they're allowed to, in any order, and keeps a
// ledger of its own. What matters most: two honest peers can race however they
// like, no session ever closes, nothing is lost without a Reset to say so, and a
// call that is refused changes nothing.
//
// A state is the part of both sessions that behaviour can depend on, as bytes.
// Slot numbers, the free list's order, a free slot's contents and a handled
// message aren't in it, so many sessions share one state. The audit checks that
// claim: a session as the code left it and the one rebuilt from its bytes must
// have the same future.
#include "session.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum : uint16_t {
    OP_CREATE = 1,
    OP_PING = 2,
    OP_SEND = 3,
    OP_EVENT = 4,
    OP_STATE = 5,
    OP_ACC = 6,
};

static constexpr uint16_t FAIL_REASON = 7;
static constexpr uint16_t REFUSE_REASON = 9;

static constexpr uint32_t MAX_MESSAGE = 64;
static constexpr uint16_t RELIABLE = 2;
static constexpr uint16_t COALESCED = 1;
static constexpr uint16_t CALLS = 1;
static constexpr uint16_t CLIENT_OBJECTS = 2;
static constexpr size_t SLOTS = RELIABLE + COALESCED + CALLS;
static constexpr size_t NOBJ = 2;

static constexpr uint8_t POISON = 0x5a;
static constexpr size_t KEY_MAX = 1024;
static constexpr uint32_t MAX_STATES = 3'000'000;
static constexpr size_t ARENA_BYTES = 384u << 20;
static constexpr size_t HT_CAP = 1u << 23;

typedef struct {
    const char *name;
    uint8_t objects, calls, sends, events, states, accs, fails;
    uint16_t quota; // objects the service will hold
    uint8_t theirs; // objects the service may create
    uint8_t nests;  // objects the client may create under another
} Shape;

// The small ones run first.
static const Shape SHAPES[] = {
    // Both coalescing classes, which share a slot.
    { .name = "merge", .objects = 1, .events = 1, .states = 2, .accs = 2, .quota = 2 },
    // An object made under one that its owner is about to destroy.
    { .name = "orphan", .calls = 1, .sends = 1, .quota = 2, .theirs = 1, .nests = 1 },
    // An object made under one that the service is about to fail.
    { .name = "nested", .objects = 1, .calls = 1, .sends = 1, .fails = 1, .quota = 2, .nests = 1 },
    // A client that fills its own queue.
    { .name = "client", .objects = 2, .calls = 1, .sends = 2, .fails = 1, .quota = 2 },
    // A service that refuses what a client was free to create, while its queue fills.
    { .name = "quota", .objects = 2, .calls = 1, .sends = 1, .events = 3, .quota = 1 },
    // Overflow, replies and failure, all on one object.
    { .name = "deep", .objects = 1, .calls = 2, .events = 3, .states = 2, .fails = 1, .quota = 2 },
    // A service that makes and ends objects of its own while its queue fills. The client
    // has room for all of them, so it never refuses one.
    { .name = "service", .calls = 1, .events = 2, .states = 1, .quota = 2, .theirs = 2 },
    // Races between objects.
    { .name = "wide", .objects = 2, .calls = 1, .events = 1, .states = 2, .fails = 1, .quota = 2 },
};
static constexpr size_t NSHAPE = sizeof(SHAPES) / sizeof(SHAPES[0]);

// ---- The world ------------------------------------------------------------

typedef struct {
    VcCell cell[2]; // [0] runs to the service, [1] to the client
    bool full[2];
} Wire;

typedef struct {
    Wire *wire;
    int tx;
} End;

static uint32_t ring_capacity(void *ctx) { return (void)ctx, 1; }
static enum VcViolation ring_room(void *ctx, uint32_t *out) {
    End *e = ctx;
    *out = e->wire->full[e->tx] ? 0 : 1;
    return VC_VIOL_NONE;
}
static enum VcViolation ring_push(void *ctx, VcCell c) {
    End *e = ctx;
    if (e->wire->full[e->tx]) return VC_VIOL_RING;
    e->wire->cell[e->tx] = c;
    e->wire->full[e->tx] = true;
    return VC_VIOL_NONE;
}
static enum VcViolation ring_pop(void *ctx, bool *has, VcCell *out) {
    End *e = ctx;
    int rx = 1 - e->tx;
    *has = e->wire->full[rx];
    if (*has) {
        *out = e->wire->cell[rx];
        e->wire->full[rx] = false;
    }
    return VC_VIOL_NONE;
}

// An object, as the world knows it.
typedef struct {
    uint8_t id;
    bool theirs;  // the service made it, and not the client
    bool held;    // theirs: the client has adopted it, and hasn't heard it destroyed
    bool heard;   // theirs: the client has heard it destroyed
    bool gone;    // whoever made it destroyed it
    bool served;  // the service holds it, as far as it has heard
    bool failed;  // the service failed it
    bool refused; // the service wouldn't take it
    bool untold;  // failed or refused, and the client hasn't heard (a failure: nor a Reset)
    bool born;    // the client's: its creation has reached the service's program
    bool heard_failed;     // the client has had the notice
    uint8_t under;         // made under obj[under - 1], or under the root if 0
    uint8_t sent, got;     // client to service, one way
    uint8_t ev, ev_top;    // service events: sent, and the last number that arrived
    uint8_t ev_base;       // events up to here are covered by a Reset
    uint8_t ev_since;      // arrivals numbered past ev_base
    uint8_t st, st_got;    // State
    uint8_t acc, acc_got;  // Accumulate, as sums
} Obj;

typedef struct {
    Obj obj[NOBJ];
    uint8_t made, ids;
    uint8_t made_theirs; // how many of `made` the service made
    uint8_t nests;       // how many were made under another
    uint8_t calls, sends, events, states, accs, fails;
    uint8_t out_call, out_obj; // the client's unanswered call
    bool answered;             // the service answered it itself
    uint8_t held_call, held_obj;
} Ledger;

typedef struct {
    Wire wire;
    End end[2];
    VcSession c, s;
    Ledger l;
    const char *bad;
} World;

static void die(const char *why) {
    fprintf(stderr, "session checker: %s\n", why);
    exit(2);
}

static VcLimits limits_for(uint16_t objects) {
    return (VcLimits){ .max_message = MAX_MESSAGE, .reliable = RELIABLE, .coalesced = COALESCED, .calls = CALLS, .objects = objects };
}

static void world_init(World *w, const Shape *sh) {
    *w = (World){};
    for (int i = 0; i < 2; ++i) w->end[i] = (End){ .wire = &w->wire, .tx = i };
    VcCells cc = { .ctx = &w->end[0], .capacity = ring_capacity, .room = ring_room, .push = ring_push, .pop = ring_pop };
    VcCells sc = cc;
    sc.ctx = &w->end[1];
    if (!vc_session_init(&w->c, VC_SIDE_CLIENT, limits_for(CLIENT_OBJECTS), cc)) die("can't build the client");
    if (!vc_session_init(&w->s, VC_SIDE_SERVICE, limits_for(sh->quota), sc)) die("can't build the service");
    if (w->c.total_slots != SLOTS || w->s.total_slots != SLOTS) die("the slot count isn't what this assumes");
}

static void world_free(World *w) {
    vc_session_free(&w->c);
    vc_session_free(&w->s);
}

// An exact copy, slot numbers and stale bytes included. Heap arrays stay the copy's own.
static void session_copy(VcSession *d, const VcSession *s) {
    VcSession keep = *d;
    *d = *s;
    d->ring = keep.ring;
    d->objects = keep.objects;
    d->pending = keep.pending;
    d->slots = keep.slots;
    d->free_stack = keep.free_stack;
    d->order_ring = keep.order_ring;
    d->rx = keep.rx;
    memcpy(d->objects, s->objects, s->objects_cap * sizeof(VcObject));
    memcpy(d->pending, s->pending, s->pending_cap * sizeof(uint64_t));
    memcpy(d->free_stack, s->free_stack, SLOTS * sizeof(uint16_t));
    memcpy(d->order_ring, s->order_ring, SLOTS * sizeof(uint16_t));
    memcpy(d->rx, s->rx, s->rx_cap);
    for (size_t i = 0; i < SLOTS; ++i) {
        uint8_t *bytes = keep.slots[i].bytes;
        d->slots[i] = s->slots[i];
        d->slots[i].bytes = bytes;
        memcpy(bytes, s->slots[i].bytes, MAX_MESSAGE);
    }
}

static void world_copy(World *d, const World *s) {
    d->wire = s->wire;
    session_copy(&d->c, &s->c);
    session_copy(&d->s, &s->s);
    d->l = s->l;
    d->bad = s->bad;
}

// ---- A state as bytes -----------------------------------------------------

// Packs into `out`, or unpacks from `in`.
typedef struct {
    uint8_t *out;
    const uint8_t *in;
    size_t n;
    bool unpack;
} Io;

static void io_bytes(Io *io, void *v, size_t n) {
    if (io->n + n > KEY_MAX) die("a state outgrew its buffer");
    if (io->unpack) memcpy(v, io->in + io->n, n);
    else memcpy(io->out + io->n, v, n);
    io->n += n;
}

static uint8_t io_u8(Io *io, uint64_t v) {
    if (!io->unpack && v > UINT8_MAX) die("a number outgrew its byte");
    uint8_t b = (uint8_t)v;
    io_bytes(io, &b, 1);
    return b;
}

// Unpacking mustn't read what it's about to write: that may be poison, not a bool.
#define F(x) ((x) = (typeof(x))io_u8(io, io->unpack ? 0 : (uint64_t)(x)))

static void io_u16(Io *io, uint16_t *v) {
    uint16_t was = io->unpack ? 0 : *v;
    uint8_t low = io_u8(io, was & 0xffu), high = io_u8(io, (uint64_t)(was >> 8));
    *v = (uint16_t)(low | (high << 8));
}

// Bytes with their trailing zeros left off.
static void io_blob(Io *io, uint8_t *v, size_t len) {
    size_t n = len;
    if (!io->unpack) {
        while (n > 0 && v[n - 1] == 0) --n;
    }
    n = io_u8(io, n);
    if (io->unpack) memset(v, 0, len);
    io_bytes(io, v, n);
}

// Leaving this out of a state is how the audit shows that it can fail.
static bool g_omit_reset = false;

static void io_session(Io *io, VcSession *s) {
    if (io->unpack) {
        // Everything that isn't part of a state is garbage, so that reading it shows.
        memset(s->objects, POISON, s->objects_cap * sizeof(VcObject));
        memset(s->pending, POISON, s->pending_cap * sizeof(uint64_t));
        memset(s->free_stack, POISON, SLOTS * sizeof(uint16_t));
        memset(s->order_ring, POISON, SLOTS * sizeof(uint16_t));
        memset(s->rx, POISON, s->rx_cap);
        for (size_t i = 0; i < SLOTS; ++i) {
            uint8_t *bytes = s->slots[i].bytes;
            memset(&s->slots[i], POISON, sizeof(VcEntry));
            s->slots[i].bytes = bytes;
            memset(bytes, POISON, MAX_MESSAGE);
        }
        s->reset_due = false;
        s->discarding = false;
    }
    F(s->closed);
    F(s->next_id);
    F(s->peer_high);
    F(s->next_call);
    F(s->objects_len);
    for (size_t i = 0; i < s->objects_len; ++i) {
        VcObject *o = &s->objects[i];
        F(o->id);
        F(o->has_failed);
        if (o->has_failed) io_u16(io, &o->failed_reason);
        else if (io->unpack) o->failed_reason = 0x5a5a;
    }
    F(s->pending_len);
    for (size_t i = 0; i < s->pending_len; ++i) F(s->pending[i]);
    F(s->owed);
    F(s->announced);
    F(s->refusal_id);
    if (s->refusal_id != 0) io_u16(io, &s->refusal_reason);
    else if (io->unpack) s->refusal_reason = 0x5a5a;
    F(s->queued_reliable);
    F(s->queued_coalesced);
    if (!g_omit_reset) F(s->reset_due);
    F(s->free_len);

    F(s->order_len);
    if (io->unpack) {
        // Queued entries take the high slots, and the queue starts where it must wrap.
        s->order_head = SLOTS - 1;
        for (size_t i = 0; i < s->order_len; ++i) s->order_ring[(s->order_head + i) % SLOTS] = (uint16_t)(SLOTS - 1 - i);
        for (size_t i = 0; i < s->free_len; ++i) s->free_stack[i] = (uint16_t)i;
        if (s->free_len + s->order_len != SLOTS) die("a state lost a slot");
    }
    for (size_t i = 0; i < s->order_len; ++i) {
        VcEntry *e = &s->slots[s->order_ring[(s->order_head + i) % SLOTS]];
        F(e->kind);
        F(e->cls);
        F(e->object);
        io_u16(io, &e->opcode);
        F(e->key);
        F(e->len);
        io_blob(io, e->bytes, e->len);
    }

    // A message that has been handled is dead.
    uint8_t part = io_u8(io, !s->rx_done && s->rx_len != 0);
    if (part) {
        F(s->rx_len);
        F(s->rx_need);
        io_blob(io, s->rx, s->rx_len);
        if (io->unpack) s->rx_done = false;
    } else if (io->unpack) {
        s->rx_len = 0;
        s->rx_need = 0;
        s->rx_done = false;
    }
}

static void io_world(Io *io, World *w) {
    for (int i = 0; i < 2; ++i) {
        F(w->wire.full[i]);
        if (w->wire.full[i]) io_blob(io, (uint8_t *)&w->wire.cell[i], VC_CELL_BYTES);
        else if (io->unpack) memset(&w->wire.cell[i], POISON, sizeof(VcCell));
    }
    io_session(io, &w->c);
    io_session(io, &w->s);
    io_bytes(io, &w->l, sizeof(w->l));
}
static_assert(sizeof(Ledger) == NOBJ * sizeof(Obj) + 15 && alignof(Ledger) == 1, "the ledger is packed as it lies");

static size_t pack(World *w, uint8_t *out) {
    Io io = { .out = out };
    io_world(&io, w);
    return io.n;
}

static void unpack(World *w, const uint8_t *key) {
    Io io = { .in = key, .unpack = true };
    io_world(&io, w);
    w->bad = nullptr;
}

// ---- What the world may do ------------------------------------------------

enum Op : uint8_t {
    A_CREATE,
    A_FLUSH_C,
    A_FLUSH_S,
    A_POLL_C,
    A_POLL_S,
    A_ANSWER,
    A_MAKE, // the service creates
    A_PING,
    A_NEST, // the client creates under this object
    A_SEND,
    A_DESTROY,
    A_EVENT,
    A_STATE,
    A_ACC,
    A_FAIL,
    A_UNMAKE, // the service destroys
    A_OPS,
};
static const char *const OP_NAME[A_OPS] = {
    "create",
    "flush client",
    "flush service",
    "poll client",
    "poll service",
    "answer",
    "service create",
    "call",
    "create under",
    "send",
    "destroy",
    "event",
    "state",
    "accumulate",
    "fail",
    "service destroy",
};

typedef struct {
    uint8_t op, obj;
} Act;

static constexpr size_t NACT = A_PING + NOBJ * (A_OPS - A_PING);

static Act act_at(size_t i) {
    if (i < A_PING) return (Act){ .op = (uint8_t)i };
    size_t k = i - A_PING;
    return (Act){ .op = (uint8_t)(A_PING + k / NOBJ), .obj = (uint8_t)(k % NOBJ) };
}

static size_t g_refusals_quota, g_resets, g_overflows_past_lifetime, g_refusals_full, g_overflows_while_held;
// Creations the service never saw, found once everything has settled.
static size_t g_under_failed, g_under_destroyed;

static void violate(World *w, const char *why) {
    if (!w->bad) w->bad = why;
}

static Obj *obj_by_id(World *w, uint64_t id) {
    for (size_t i = 0; i < NOBJ; ++i) {
        if (w->l.obj[i].id != 0 && w->l.obj[i].id == id) return &w->l.obj[i];
    }
    return nullptr;
}

// True if the call went through. A closed session is always wrong here.
static bool went(World *w, VcErr e) {
    if (e.kind == VC_ERR_CLOSED) violate(w, "a benign race closed the session");
    return e.kind == VC_OK;
}

static void add_byte(uint8_t *dst, const uint8_t *src, size_t len) {
    if (len == 1) dst[0] = (uint8_t)(dst[0] + src[0]);
}

// The ID that leads a creation's body.
static uint64_t announced(const VcEvent *ev) {
    uint64_t id = 0;
    for (size_t i = 0; i < 8 && i < ev->body_len; ++i) id |= (uint64_t)ev->body[i] << (i * 8);
    return id;
}

// An object the client may name.
static bool client_holds(const Obj *o) { return o->theirs ? o->held : o->id != 0 && !o->gone; }

// True if a creation or destruction of the service's is waiting to be sent.
static bool lifetime_queued(const VcSession *s) {
    for (size_t i = 0; i < s->order_len; ++i) {
        const VcEntry *e = &s->slots[s->order_ring[(s->order_head + i) % SLOTS]];
        if (e->kind != VC_ENT_REPLY && e->kind != VC_ENT_COALESCED && (e->opcode == OP_CREATE || e->opcode == VC_OP_DESTROY)) return true;
    }
    return false;
}

// The object's creation was discarded, once everything has been read.
static bool stillborn(const Obj *o) { return !o->theirs && o->under != 0 && !o->born; }

// The object another was made under.
static const Obj *parent_of(const Ledger *l, const Obj *o) { return &l->obj[o->under - 1]; }

// True if the service made the object and has destroyed it: then there's no reason to give.
static bool destroyed_by_service(const Obj *p) { return p->theirs && p->gone; }

static bool poll_client(World *w) {
    VcEvent ev = {};
    if (!went(w, vc_session_next(&w->c, &ev)) || ev.kind == VC_EV_NONE) return false;
    Ledger *l = &w->l;
    switch (ev.kind) {
    case VC_EV_REQUEST: {
        if (ev.opcode == OP_CREATE) {
            Obj *made = obj_by_id(w, announced(&ev));
            if (!made || !made->theirs || ev.body_len != 8) violate(w, "a creation nobody asked for");
            else if (!went(w, vc_session_adopt(&w->c, made->id))) violate(w, "an announced object couldn't be adopted");
            else made->held = true;
            break;
        }
        Obj *o = obj_by_id(w, ev.object);
        if (!o || ev.body_len != 1) {
            violate(w, "the client was handed something nobody sent");
            break;
        }
        if (o->theirs ? o->heard : o->gone) violate(w, "an event reached a destroyed object");
        uint8_t v = ev.body[0];
        if (ev.opcode == OP_EVENT) {
            if (v <= o->ev_top || v > o->ev) violate(w, "events out of order, twice or never sent");
            o->ev_top = v;
            if (v > o->ev_base) ++o->ev_since;
        } else if (ev.opcode == OP_STATE) {
            if (v <= o->st_got || v > o->st) violate(w, "State went backwards");
            o->st_got = v;
        } else if (ev.opcode == OP_ACC) {
            o->acc_got = (uint8_t)(o->acc_got + v);
            if (o->acc_got > o->acc) violate(w, "Accumulate delivered more than was sent");
        } else {
            violate(w, "the client was handed something nobody sent");
        }
        break;
    }
    case VC_EV_REPLY: {
        if (l->out_call == 0 || ev.call != l->out_call) {
            violate(w, "a reply to a call that wasn't made");
            break;
        }
        const Obj *o = &l->obj[l->out_obj];
        const Obj *p = o->under != 0 ? parent_of(l, o) : nullptr;
        bool lost = stillborn(o);
        uint16_t got = ev.status_or_reason;
        // A request on an object that never came to be fails with the reason (CDS 6.10).
        bool ok = false;
        if (got == VC_STATUS_OK) ok = l->answered;
        else if (got == VC_STATUS_GONE) ok = o->gone || (lost && (destroyed_by_service(p) || p->refused));
        else if (got == VC_STATUS_FAILED + FAIL_REASON) ok = o->failed || (lost && p->failed);
        else if (got == VC_STATUS_FAILED + REFUSE_REASON) ok = o->refused;
        if (!ok) violate(w, "a call was answered with something that didn't happen");
        l->out_call = l->out_obj = 0;
        l->answered = false;
        break;
    }
    case VC_EV_FAILED: {
        Obj *o = obj_by_id(w, ev.object);
        bool under_failed = o && stillborn(o) && parent_of(l, o)->failed;
        if (!o || !(o->failed || o->refused || under_failed) || ev.status_or_reason != (o->refused ? REFUSE_REASON : FAIL_REASON)) {
            violate(w, "a failure that didn't happen");
            break;
        }
        o->untold = false;
        o->heard_failed = true;
        break;
    }
    case VC_EV_RESET:
        ++g_resets;
        for (size_t i = 0; i < NOBJ; ++i) {
            Obj *o = &l->obj[i];
            o->ev_base = o->ev;
            o->ev_since = 0;
            // A refusal is never dropped, so a Reset doesn't stand in for one.
            if (!o->refused) o->untold = false;
        }
        break;
    case VC_EV_DESTROYED: {
        Obj *o = obj_by_id(w, ev.object);
        if (!o || !o->theirs || !o->gone) {
            violate(w, "a destruction that didn't happen");
            break;
        }
        o->held = false;
        o->heard = true;
        break;
    }
    case VC_EV_NONE:
    case VC_EV_RELEASE: violate(w, "the client was handed something nobody sent"); break;
    }
    return true;
}

static bool poll_service(World *w) {
    VcEvent ev = {};
    if (!went(w, vc_session_next(&w->s, &ev)) || ev.kind == VC_EV_NONE) return false;
    Ledger *l = &w->l;
    if (ev.kind == VC_EV_DESTROYED) {
        Obj *o = obj_by_id(w, ev.object);
        if (!o || o->theirs || !o->gone) violate(w, "a destruction that didn't happen");
        else o->served = false;
        return true;
    }
    if (ev.kind != VC_EV_REQUEST) {
        violate(w, "the service was handed something nobody sent");
        return true;
    }
    if (ev.opcode == OP_CREATE) {
        uint64_t id = announced(&ev);
        Obj *o = obj_by_id(w, id);
        if (!o || o->theirs || ev.body_len != 8) {
            violate(w, "a creation nobody asked for");
            return true;
        }
        if (o->born) violate(w, "an object was created twice");
        o->born = true;
        if (ev.object != (o->under != 0 ? parent_of(l, o)->id : 0)) violate(w, "a creation arrived under the wrong object");
        if (o->under != 0 && parent_of(l, o)->failed) violate(w, "a creation was taken under a failed object");
        VcErr e = vc_session_adopt(&w->s, id);
        if (e.kind == VC_ERR_QUOTA) {
            if (w->s.queued_reliable == RELIABLE) ++g_refusals_full;
            ++g_refusals_quota;
            o->refused = true;
            o->untold = true;
            if (!went(w, vc_session_refuse(&w->s, id, REFUSE_REASON))) violate(w, "a refusal couldn't be sent");
        } else if (went(w, e)) {
            o->served = true;
        } else {
            violate(w, "an announced object couldn't be adopted");
        }
        return true;
    }
    Obj *o = obj_by_id(w, ev.object);
    if (!o) {
        violate(w, "a request for no object");
        return true;
    }
    if (o->failed || o->refused) violate(w, "a failed object took a request");
    if (!o->served) violate(w, "a request reached an object the service doesn't hold");
    if (ev.opcode == OP_SEND) {
        if (ev.body_len != 1 || ev.body[0] != o->got + 1 || ev.body[0] > o->sent) violate(w, "sends out of order, twice or lost");
        else ++o->got;
    } else if (ev.opcode == OP_PING) {
        if (ev.call == 0 || ev.call != l->out_call || l->held_call != 0) violate(w, "a call that wasn't made");
        l->held_call = (uint8_t)ev.call;
        l->held_obj = (uint8_t)(o - l->obj);
    } else {
        violate(w, "the service was handed something nobody sent");
    }
    return true;
}

static bool answer(World *w) {
    Ledger *l = &w->l;
    const Obj *o = &l->obj[l->held_obj];
    VcErr e = vc_session_reply(&w->s, o->id, l->held_call, VC_STATUS_OK, nullptr, 0, nullptr, 0);
    if (!went(w, e)) {
        violate(w, "a reply that was owed had no place");
        return false;
    }
    l->answered = true;
    l->held_call = l->held_obj = 0;
    return true;
}

// What must be true of a session between any two actions.
static const char *session_sound(const VcSession *s) {
    if (s->closed != VC_VIOL_NONE) return "a benign race closed the session";
    if (s->free_len + s->order_len != SLOTS) return "a slot was lost or made";
    bool used[SLOTS] = {};
    uint16_t reliable = 0, coalesced = 0, replies = 0;
    for (size_t i = 0; i < s->free_len; ++i) {
        uint16_t slot = s->free_stack[i];
        if (slot >= SLOTS || used[slot]) return "a slot is in two places";
        used[slot] = true;
    }
    for (size_t i = 0; i < s->order_len; ++i) {
        uint16_t slot = s->order_ring[(s->order_head + i) % SLOTS];
        if (slot >= SLOTS || used[slot]) return "a slot is in two places";
        used[slot] = true;
        switch (s->slots[slot].kind) {
        case VC_ENT_RELIABLE:
        case VC_ENT_LIFETIME: ++reliable; break;
        case VC_ENT_COALESCED: ++coalesced; break;
        case VC_ENT_REPLY: ++replies; break;
        }
    }
    if (reliable != s->queued_reliable || coalesced != s->queued_coalesced) return "a queue is miscounted";
    if (reliable > RELIABLE || coalesced > COALESCED || replies > CALLS) return "a queue outgrew its limit";
    if (s->pending_len > CALLS || s->owed > CALLS) return "more calls than were agreed";
    if (s->objects_len < 1 || s->objects_len > s->objects_cap) return "the object table overflowed";
    // Nothing is read while one is held, so a flush must be what frees it: and one is
    // only owed, as vc_session_backlog and vc_session_need tell it, with something queued.
    if (s->refusal_id != 0 && s->queued_reliable < RELIABLE) return "a refusal is held with room for it";
    for (size_t i = 1; i < s->objects_len; ++i) {
        if (s->objects[i].id <= s->objects[i - 1].id) return "the object table is out of order";
    }
    return nullptr;
}

typedef struct {
    bool done;        // a new state to keep
    bool refused;     // the session said no
    const char *what; // a violation
} Step;

static Step step(World *w, Act a, const Shape *sh) {
    Ledger *l = &w->l;
    Obj *o = &l->obj[a.obj];
    VcErr e = {};
    switch ((enum Op)a.op) {
    case A_CREATE: {
        if (l->made - l->made_theirs - l->nests == sh->objects) return (Step){};
        uint64_t id = 0;
        e = vc_session_create(&w->c, 0, OP_CREATE, nullptr, 0, nullptr, 0, &id);
        if (!went(w, e)) break;
        if (id == 0 || id >= 8 || (l->ids & (1u << id)) != 0) {
            violate(w, "an ID was used twice, or isn't the client's");
            break;
        }
        l->ids |= (uint8_t)(1u << id);
        l->obj[l->made++] = (Obj){ .id = (uint8_t)id };
        break;
    }
    case A_FLUSH_C:
        e = vc_session_flush(&w->c);
        (void)went(w, e);
        break;
    case A_FLUSH_S:
        e = vc_session_flush(&w->s);
        (void)went(w, e);
        break;
    case A_POLL_C: (void)poll_client(w); break;
    case A_POLL_S: (void)poll_service(w); break;
    case A_ANSWER:
        if (l->held_call == 0) return (Step){};
        (void)answer(w);
        break;
    case A_MAKE: {
        if (l->made_theirs == sh->theirs) return (Step){};
        uint64_t id = 0;
        e = vc_session_create(&w->s, 0, OP_CREATE, nullptr, 0, nullptr, 0, &id);
        if (!went(w, e)) break;
        if (id == 0 || id >= 8 || (l->ids & (1u << id)) != 0) {
            violate(w, "an ID was used twice, or isn't the service's");
            break;
        }
        l->ids |= (uint8_t)(1u << id);
        l->obj[l->made++] = (Obj){ .id = (uint8_t)id, .theirs = true, .served = true };
        ++l->made_theirs;
        break;
    }
    case A_UNMAKE:
        if (!o->theirs || !o->served) return (Step){};
        e = vc_session_destroy(&w->s, o->id);
        if (went(w, e)) {
            o->gone = true;
            o->served = false;
        }
        break;
    case A_PING: {
        if (!client_holds(o) || l->calls == sh->calls || l->out_call != 0) return (Step){};
        uint64_t call = 0;
        e = vc_session_call(&w->c, o->id, OP_PING, nullptr, 0, nullptr, 0, &call);
        if (!went(w, e)) break;
        if (call == 0 || call > UINT8_MAX) violate(w, "a call has no number");
        l->out_call = (uint8_t)call;
        l->out_obj = a.obj;
        ++l->calls;
        break;
    }
    case A_NEST: {
        if (l->nests == sh->nests || l->made == NOBJ || !client_holds(o) || o->under != 0) return (Step){};
        uint64_t id = 0;
        e = vc_session_create(&w->c, o->id, OP_CREATE, nullptr, 0, nullptr, 0, &id);
        if (!went(w, e)) break;
        if (id == 0 || id >= 8 || (l->ids & (1u << id)) != 0) {
            violate(w, "an ID was used twice, or isn't the client's");
            break;
        }
        if (o->heard_failed) violate(w, "an object was made under one known to have failed");
        l->ids |= (uint8_t)(1u << id);
        l->obj[l->made++] = (Obj){ .id = (uint8_t)id, .under = (uint8_t)(a.obj + 1) };
        ++l->nests;
        break;
    }
    case A_SEND: {
        if (!client_holds(o) || l->sends == sh->sends) return (Step){};
        uint8_t v = (uint8_t)(o->sent + 1);
        e = vc_session_send(&w->c, o->id, OP_SEND, nullptr, 0, &v, 1);
        if (!went(w, e)) break;
        ++o->sent;
        ++l->sends;
        break;
    }
    case A_DESTROY:
        if (o->theirs || !client_holds(o)) return (Step){};
        e = vc_session_destroy(&w->c, o->id);
        if (went(w, e)) o->gone = true;
        break;
    case A_EVENT: {
        if (!o->served || l->events == sh->events) return (Step){};
        uint8_t v = (uint8_t)(o->ev + 1);
        bool overflows = w->s.queued_reliable == RELIABLE && lifetime_queued(&w->s);
        bool held = w->s.refusal_id != 0;
        e = vc_session_send(&w->s, o->id, OP_EVENT, nullptr, 0, &v, 1);
        if (!went(w, e)) break;
        if (overflows) ++g_overflows_past_lifetime;
        if (held) ++g_overflows_while_held;
        if (o->failed) violate(w, "a failed object sent an event");
        ++o->ev;
        ++l->events;
        break;
    }
    case A_STATE: {
        if (!o->served || l->states == sh->states) return (Step){};
        uint8_t v = (uint8_t)(o->st + 1);
        e = vc_session_state(&w->s, o->id, OP_STATE, 0, &v, 1);
        if (!went(w, e)) break;
        if (o->failed) violate(w, "a failed object sent an event");
        ++o->st;
        ++l->states;
        break;
    }
    case A_ACC: {
        if (!o->served || l->accs == sh->accs) return (Step){};
        uint8_t v = 1;
        e = vc_session_accumulate(&w->s, o->id, OP_ACC, 0, &v, 1, add_byte);
        if (!went(w, e)) break;
        if (o->failed) violate(w, "a failed object sent an event");
        ++o->acc;
        ++l->accs;
        break;
    }
    case A_FAIL:
        if (!o->served || o->failed || l->fails == sh->fails) return (Step){};
        e = vc_session_fail(&w->s, o->id, FAIL_REASON);
        if (!went(w, e)) break;
        o->failed = true;
        o->untold = true;
        ++l->fails;
        break;
    case A_OPS: return (Step){};
    }
    if (!w->bad) w->bad = session_sound(&w->c);
    if (!w->bad) w->bad = session_sound(&w->s);
    if (w->bad) return (Step){ .done = true, .what = w->bad };
    if (e.kind != VC_OK) return (Step){ .refused = true };
    return (Step){ .done = true };
}

// Let both sides read and write until nothing more happens. What is promised
// has to be true by then. The world is spent.
static const char *settle(World *w) {
    for (int round = 0; round < 64; ++round) {
        bool moved = false;
        VcSession *side[2] = { &w->c, &w->s };
        for (int i = 0; i < 2; ++i) {
            bool filled = w->wire.full[0] || w->wire.full[1];
            size_t before = side[i]->order_len;
            bool reset = side[i]->reset_due;
            (void)went(w, vc_session_flush(side[i]));
            moved |= before != side[i]->order_len || reset != side[i]->reset_due || filled != (w->wire.full[0] || w->wire.full[1]);
        }
        for (int i = 0; i < 2; ++i) {
            bool had = w->wire.full[i];
            // The service reads what runs to it, and the client the other way.
            for (int n = 0; n < 8 && (i == 0 ? poll_service(w) : poll_client(w)); ++n) moved = true;
            moved |= had && !w->wire.full[i];
        }
        if (w->l.held_call != 0) moved |= answer(w);
        if (w->bad) return w->bad;
        const char *why = session_sound(&w->c);
        if (!why) why = session_sound(&w->s);
        if (why) return why;
        if (!moved) break;
    }
    if (vc_session_backlog(&w->c) || vc_session_backlog(&w->s) || w->wire.full[0] || w->wire.full[1]) return "a queue never drained";
    if (w->l.out_call != 0) return "a call was never answered";
    for (size_t i = 0; i < NOBJ; ++i) {
        const Obj *o = &w->l.obj[i];
        if (o->id == 0) continue;
        bool at_service = false, at_client = false;
        for (size_t k = 0; k < w->s.objects_len; ++k) at_service |= w->s.objects[k].id == o->id;
        for (size_t k = 0; k < w->c.objects_len; ++k) at_client |= w->c.objects[k].id == o->id;
        if (o->gone && !o->theirs && at_service) return "the service still holds what the client destroyed";
        if (o->gone && o->theirs && at_client) return "the client still holds what the service destroyed";
        bool lost = stillborn(o);
        if (lost) {
            const Obj *p = parent_of(&w->l, o);
            if (destroyed_by_service(p)) {
                ++g_under_destroyed;
            } else if (p->failed) {
                ++g_under_failed;
                if (!o->gone && !o->heard_failed) return "an object under a failed one was never told";
            } else if (!p->refused) {
                return "a creation was discarded for no reason";
            }
        }
        // A send can cross the service's own destruction of the object, and then it's discarded.
        if (!o->failed && !o->refused && !lost && !destroyed_by_service(o) && o->got != o->sent) return "a send was accepted and never arrived";
        if (o->gone) continue;
        if (o->theirs && !at_client) return "the client never heard of an object the service made";
        if (!o->refused && !lost && !at_service) return "the service lost an object";
        if (o->ev_since != o->ev - o->ev_base) return "events were lost, and nobody was told";
        if (o->untold) return "an object failed, and the client was never told";
        if (o->st_got != o->st) return "the latest State never arrived";
        if (o->acc_got != o->acc) return "Accumulate lost a value";
    }
    return nullptr;
}

// ---- The search -----------------------------------------------------------

typedef struct {
    uint8_t *arena;
    size_t used;
    size_t *at;       // where each state's bytes start
    uint16_t *len;
    uint32_t *parent;
    uint8_t *act;
    uint32_t *table; // state number plus one
    uint32_t count;
} Seen;

static void *grab(size_t n) {
    void *p = calloc(n, 1);
    if (!p) die("out of memory");
    return p;
}

static void seen_init(Seen *s) {
    *s = (Seen){ .arena = grab(ARENA_BYTES),
                 .at = grab(MAX_STATES * sizeof(size_t)),
                 .len = grab(MAX_STATES * sizeof(uint16_t)),
                 .parent = grab(MAX_STATES * sizeof(uint32_t)),
                 .act = grab(MAX_STATES),
                 .table = grab(HT_CAP * sizeof(uint32_t)) };
}

static void seen_free(Seen *s) {
    free(s->arena);
    free(s->at);
    free(s->len);
    free(s->parent);
    free(s->act);
    free(s->table);
}

// False if the search is out of room.
static bool seen_add(Seen *s, const uint8_t *key, size_t n, uint32_t parent, uint8_t act) {
    uint64_t h = 0xcbf2'9ce4'8422'2325ULL;
    for (size_t i = 0; i < n; ++i) h = (h ^ key[i]) * 0x100'0000'01b3ULL;
    size_t slot = (size_t)(h & (HT_CAP - 1));
    while (s->table[slot] != 0) {
        uint32_t k = s->table[slot] - 1;
        if (s->len[k] == n && memcmp(s->arena + s->at[k], key, n) == 0) return true;
        slot = (slot + 1) & (HT_CAP - 1);
    }
    if (s->count == MAX_STATES || s->used + n > ARENA_BYTES) return false;
    memcpy(s->arena + s->used, key, n);
    s->at[s->count] = s->used;
    s->len[s->count] = (uint16_t)n;
    s->parent[s->count] = parent;
    s->act[s->count] = act;
    s->used += n;
    s->table[slot] = ++s->count;
    return true;
}

static void print_trace(const Seen *s, uint32_t at, const Act *last) {
    uint8_t path[256];
    size_t n = 0;
    for (; at != 0 && n < sizeof(path); at = s->parent[at]) path[n++] = s->act[at];
    fprintf(stderr, "  trace:");
    while (n > 0) {
        Act a = act_at(path[--n]);
        if (a.op >= A_PING) fprintf(stderr, " [%s %u]", OP_NAME[a.op], (unsigned)a.obj);
        else fprintf(stderr, " [%s]", OP_NAME[a.op]);
    }
    if (last) {
        if (last->op >= A_PING) fprintf(stderr, " [%s %u]", OP_NAME[last->op], (unsigned)last->obj);
        else fprintf(stderr, " [%s]", OP_NAME[last->op]);
    }
    fprintf(stderr, "\n");
}

typedef struct {
    World parent, next, real, built, a, b;
} Bench;

// Two worlds with one key must be one world: the same verdict now, and the same
// key after every action. That holds from there on by induction.
static bool same_future(Bench *bn, const World *real, const uint8_t *key, const Shape *sh) {
    uint8_t ka[KEY_MAX], kb[KEY_MAX];
    world_copy(&bn->real, real);
    unpack(&bn->built, key);
    world_copy(&bn->a, &bn->real);
    world_copy(&bn->b, &bn->built);
    const char *va = settle(&bn->a), *vb = settle(&bn->b);
    if ((va == nullptr) != (vb == nullptr) || (va && strcmp(va, vb) != 0)) return false;
    for (size_t i = 0; i < NACT; ++i) {
        world_copy(&bn->a, &bn->real);
        world_copy(&bn->b, &bn->built);
        Step x = step(&bn->a, act_at(i), sh), y = step(&bn->b, act_at(i), sh);
        if (x.done != y.done || x.refused != y.refused || (x.what == nullptr) != (y.what == nullptr)) return false;
        if (!x.done || x.what) continue;
        size_t na = pack(&bn->a, ka), nb = pack(&bn->b, kb);
        if (na != nb || memcmp(ka, kb, na) != 0) return false;
    }
    return true;
}

static bool wanted(const Shape *sh, enum Op op) {
    switch (op) {
    case A_ANSWER:
    case A_PING: return sh->calls > 0;
    case A_MAKE:
    case A_UNMAKE: return sh->theirs > 0;
    case A_CREATE: return sh->objects > 0;
    case A_DESTROY: return sh->objects > 0 || sh->nests > 0;
    case A_NEST: return sh->nests > 0;
    case A_SEND: return sh->sends > 0;
    case A_EVENT: return sh->events > 0;
    case A_STATE: return sh->states > 0;
    case A_ACC: return sh->accs > 0;
    case A_FAIL: return sh->fails > 0;
    case A_FLUSH_C:
    case A_FLUSH_S:
    case A_POLL_C:
    case A_POLL_S:
    case A_OPS: break;
    }
    return true;
}

// Null if the shape holds. With `report` false only the verdict is wanted.
static const char *explore(const Shape *sh, bool report) {
    static Bench bn;
    World *worlds[] = { &bn.parent, &bn.next, &bn.real, &bn.built, &bn.a, &bn.b };
    for (size_t i = 0; i < sizeof(worlds) / sizeof(worlds[0]); ++i) world_init(worlds[i], sh);
    Seen sn;
    seen_init(&sn);
    g_refusals_quota = g_resets = g_overflows_past_lifetime = g_refusals_full = g_overflows_while_held = 0;
    g_under_failed = g_under_destroyed = 0;

    uint8_t key[KEY_MAX], was[KEY_MAX];
    size_t n = pack(&bn.parent, key);
    (void)seen_add(&sn, key, n, 0, 0);
    size_t fired[A_OPS] = {}, turned_down[A_OPS] = {};
    const char *why = nullptr;
    uint32_t at = 0;
    Act last = {};
    bool have_last = false;
    for (; at < sn.count && !why; ++at) {
        const uint8_t *from = sn.arena + sn.at[at];
        unpack(&bn.parent, from);
        // Settling and auditing use the counters too, so keep what the steps did.
        size_t quota = g_refusals_quota, resets = g_resets, past = g_overflows_past_lifetime, held = g_overflows_while_held;
        world_copy(&bn.a, &bn.parent);
        why = settle(&bn.a);
        g_refusals_quota = quota;
        g_resets = resets;
        g_overflows_past_lifetime = past;
        g_overflows_while_held = held;
        if (why) break;
        for (size_t i = 0; i < NACT && !why; ++i) {
            Act a = act_at(i);
            unpack(&bn.next, from);
            Step r = step(&bn.next, a, sh);
            if (r.refused) {
                // What was refused is as if it had never been asked (CDS 6.16).
                n = pack(&bn.next, key);
                size_t m = pack(&bn.parent, was);
                if (n != m || memcmp(key, was, n) != 0) why = "a refused call changed something";
                else ++turned_down[a.op];
            } else if (r.what) {
                why = r.what;
            } else if (r.done) {
                ++fired[a.op];
                n = pack(&bn.next, key);
                // The audit, on every state reached.
                quota = g_refusals_quota;
                resets = g_resets;
                past = g_overflows_past_lifetime;
                held = g_overflows_while_held;
                if (!same_future(&bn, &bn.next, key, sh)) why = "one key, two futures";
                g_refusals_quota = quota;
                g_resets = resets;
                g_overflows_past_lifetime = past;
                g_overflows_while_held = held;
                if (!why && !seen_add(&sn, key, n, at, (uint8_t)i)) why = "INCOMPLETE";
            }
            if (why) {
                last = a;
                have_last = true;
            }
        }
        if (why) break;
    }

    // A pass in which something never happened says nothing about it.
    bool uncovered = false;
    if (!why) {
        for (size_t i = 0; i < A_OPS; ++i) {
            if (wanted(sh, (enum Op)i) && fired[i] == 0) {
                if (report) fprintf(stderr, "session checker: %s never happened in shape %s\n", OP_NAME[i], sh->name);
                why = "an action never happened";
            }
        }
        if (!why && sh->quota < sh->objects && g_refusals_quota == 0) why = "nothing was ever refused for quota";
        if (!why && sh->events > RELIABLE && g_resets == 0) why = "no Reset was ever sent";
        if (!why && sh->sends > 1 && (turned_down[A_SEND] == 0 || turned_down[A_DESTROY] == 0)) why = "a full queue never refused a send and a destructor";
        if (!why && sh->theirs > 0 && sh->events > 0 && (turned_down[A_MAKE] == 0 || turned_down[A_UNMAKE] == 0)) {
            why = "a full queue never refused the service's create and destroy";
        }
        if (!why && sh->theirs > 0 && sh->events > 0 && g_overflows_past_lifetime == 0) why = "nothing overflowed past a queued creation or destruction";
        if (!why && sh->quota < sh->objects && sh->events > 0 && g_refusals_full == 0) why = "no refusal ever met a full queue";
        if (!why && sh->quota < sh->objects && sh->events > RELIABLE && g_overflows_while_held == 0) why = "nothing overflowed while a refusal was held";
        if (!why && sh->nests > 0 && sh->fails > 0 && g_under_failed == 0) why = "nothing was ever made under a failed object";
        if (!why && sh->nests > 0 && sh->theirs > 0 && g_under_destroyed == 0) why = "nothing was ever made under a destroyed object";
        if (!why && report && sh->nests > 0) {
            printf("session checker: shape %s discarded creations %zu times under a failed object, %zu under a destroyed one\n", sh->name, g_under_failed, g_under_destroyed);
        }
        uncovered = why != nullptr;
    }

    if (report) {
        if (!why) {
            printf("session checker: shape %s holds (%u states)\n", sh->name, sn.count);
        } else {
            fprintf(stderr, "session checker FAIL in the search, shape %s: %s (%u states)\n", sh->name, why, sn.count);
            if (!uncovered && strcmp(why, "INCOMPLETE") != 0) print_trace(&sn, at, have_last ? &last : nullptr);
        }
        fflush(stdout);
    }
    seen_free(&sn);
    for (size_t i = 0; i < sizeof(worlds) / sizeof(worlds[0]); ++i) world_free(worlds[i]);
    return why;
}

static bool audit_can_fail(void) {
    g_omit_reset = true;
    // It takes a shape with a Reset to lose.
    const Shape *deep = nullptr;
    for (size_t i = 0; i < NSHAPE; ++i) {
        if (strcmp(SHAPES[i].name, "deep") == 0) deep = &SHAPES[i];
    }
    const char *why = explore(deep, false);
    g_omit_reset = false;
    return why && strcmp(why, "one key, two futures") == 0;
}

int main(int argc, char **argv) {
    bool failed = false;
    for (size_t i = 0; i < NSHAPE; ++i) {
        if (argc > 1 && strcmp(argv[1], SHAPES[i].name) != 0) continue;
        // One broken shape settles it, and a seeded flaw needn't wait for the rest.
        failed = explore(&SHAPES[i], true) != nullptr;
        if (failed) break;
    }
    if (failed) return 1;
    // Only once the search holds: a broken session could stop this short of the audit.
    if (!audit_can_fail()) {
        fprintf(stderr, "session checker: the audit can't fail\n");
        return 2;
    }
    printf("session checker: clean model holds\n");
    return 0;
}
