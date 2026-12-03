// SPDX-License-Identifier: BSD-2-Clause
// Tagged-union object arena, Endpoints (synchronous calls with capability transfer),
// Signals, and WaitSets. Freestanding C23 (port of experiments/lease/src/ipc.rs).
#pragma once

#include "qk_core.h"

static constexpr size_t QK_MAX_OBJECTS = 64;
static constexpr size_t QK_WS_MAX_MEMBERS = 8;
static constexpr size_t QK_WS_MAX_READY = 16;
static constexpr uint32_t QK_NO_GIFT = UINT32_MAX;

enum QkThreadState : uint8_t {
    QK_THR_IDLE = 0,
    QK_THR_CALLING,
    QK_THR_ANSWERED_OK,
    QK_THR_ANSWERED_GONE,
    QK_THR_PARKED,
    QK_THR_WOKEN,
};

enum QkIpcErr : uint8_t {
    QK_IPC_OK = 0,
    QK_IPC_DEAD,
    QK_IPC_BUSY,
    QK_IPC_STALE,
    QK_IPC_GONE,
    QK_IPC_NOTHING,
    QK_IPC_FULL,
    QK_IPC_BAD_CAP,
};

enum QkObjKind : uint8_t {
    QK_OBJ_FREE = 0,
    QK_OBJ_ENDPOINT,
    QK_OBJ_SIGNAL,
    QK_OBJ_WAITSET,
};

enum QkWatchKind : uint8_t {
    QK_WATCH_NONE = 0,
    QK_WATCH_SIGNAL,
    QK_WATCH_NO_SENDERS,
    QK_WATCH_ENDPOINT_CALL,
};

static constexpr uint16_t QK_NO_DOM = UINT16_MAX;

typedef struct {
    bool active;
    uint16_t from;
    uint32_t gen;
    uint64_t arg;
    bool has_gift;
    uint32_t gift_slot;
} QkCallMsg;

// Who to tell when a source fires: one member of one WaitSet. A source has one
// watcher for each thing it can report, so firing is a single step.
typedef struct {
    bool on;
    uint8_t member;
    QkHandle ws;
} QkWatchRef;

// An Endpoint has no owner. Whoever holds its one server capability serves it, and it
// ends when that capability does. Callers wait in a first-come queue threaded through
// the per-domain links in QkIpc: a domain makes one call at a time.
typedef struct {
    bool has_server;
    uint32_t senders;
    bool noticed_no_senders;
    QkCallMsg active;
    uint16_t q_head;
    uint16_t q_tail;
    QkWatchRef on_call;
    QkWatchRef on_no_senders;
} QkEndpointObj;

typedef struct {
    QkWatchRef on_raise;
} QkSignalObj;

typedef struct {
    enum QkWatchKind kind;
    QkHandle source;
    uint64_t key;
    bool queued;
} QkWsMember;

// A WaitSet has no owner either: it wakes whoever is asleep on it.
typedef struct {
    uint16_t waiter;
    QkWsMember members[QK_WS_MAX_MEMBERS];
    uint64_t ready[QK_WS_MAX_READY];
    size_t ready_len;
} QkWaitSetObj;

typedef struct {
    enum QkObjKind kind;
    uint32_t gen;
    union {
        QkEndpointObj ep;
        QkSignalObj sig;
        QkWaitSetObj ws;
    };
} QkObject;

#ifdef QK_CHECK_FLAWS
enum QkIpcFlaw : uint8_t {
    QK_IFLAW_NONE = 0,
    QK_IFLAW_GIFT_TAKEN_AT_CALL,
    QK_IFLAW_GIFT_COPIED,
    QK_IFLAW_DEATH_LEAVES_CALLERS,
    QK_IFLAW_DROPPED_REPLY_LEAVES_CALLER,
    QK_IFLAW_REPLY_NO_GENERATION,
    QK_IFLAW_NO_RESERVE,
    QK_IFLAW_FULL_TABLE_DROPS_GIFT,
    QK_IFLAW_NO_WAKE_ON_RAISE,
    QK_IFLAW_QUEUED_STAYS_SET,
    QK_IFLAW_NO_COALESCE,
    QK_IFLAW_REMOVE_LEAVES_QUEUED,
    QK_IFLAW_IN_FLIGHT_NOT_COUNTED,
    QK_IFLAW_DEATH_KEEPS_SENDERS,
    QK_IFLAW_WATCH_MISSES_PAST,
    QK_IFLAW_LAST_CALLER_FIRST,
    QK_IFLAW_CALL_WAKES_NOBODY,
    QK_IFLAW_OBJECT_NEVER_FREED,
};
#endif

typedef struct {
    QkDomainTable *doms;
    QkObject objs[QK_MAX_OBJECTS];
    size_t cap_objs;
    size_t cap_slots;
    enum QkThreadState thr[QK_MAX_DOMAINS];
    uint64_t thr_val[QK_MAX_DOMAINS];
    uint32_t thr_gift_slot[QK_MAX_DOMAINS];
    uint64_t thr_deadline[QK_MAX_DOMAINS];
    QkHandle thr_waitset[QK_MAX_DOMAINS];
    // A queued call lives with its caller, linked to its neighbours in the queue.
    QkCallMsg call[QK_MAX_DOMAINS];
    QkHandle call_ep[QK_MAX_DOMAINS];
    uint16_t q_next[QK_MAX_DOMAINS];
    uint16_t q_prev[QK_MAX_DOMAINS];
    bool swept[QK_MAX_DOMAINS]; // qk_ipc_domain_died has run for this dying domain.
#ifdef QK_CHECK_FLAWS
    enum QkIpcFlaw flaw;
    bool has_limbo;
    QkCap limbo;
#endif
} QkIpc;

void qk_ipc_init(QkIpc *ipc, QkDomainTable *doms, size_t max_objs, size_t max_slots);

bool qk_obj_alloc(QkIpc *ipc, enum QkObjKind kind, QkHandle *out);
QkObject *qk_obj_deref(QkIpc *ipc, QkHandle h);
void qk_obj_free(QkIpc *ipc, QkHandle h);

// An object lives as long as the capability that stands for it: an Endpoint's server
// capability, a Signal's, a WaitSet's. Closing that one, or its holder dying, frees
// the object, and capabilities that only refer to it (client, raiser) go stale.
bool qk_ipc_new_endpoint(QkIpc *ipc, QkHandle *out_ep);
bool qk_ipc_new_signal(QkIpc *ipc, QkHandle *out_sig);
bool qk_ipc_new_waitset(QkIpc *ipc, QkHandle *out_ws);
bool qk_ipc_grant_client(QkIpc *ipc, uint16_t dom, uint32_t slot, QkHandle ep, uint64_t badge);
bool qk_ipc_grant_server(QkIpc *ipc, uint16_t dom, uint32_t slot, QkHandle ep);

enum QkIpcErr qk_ipc_call(QkIpc *ipc, uint16_t from, uint32_t ep_slot, uint64_t arg, uint32_t gift_slot);
enum QkIpcErr qk_ipc_try_recv(QkIpc *ipc, uint16_t srv, uint32_t ep_slot,
                              uint16_t *out_from, uint64_t *out_arg, uint32_t *out_gift_slot);
enum QkIpcErr qk_ipc_reply(QkIpc *ipc, uint16_t srv, uint32_t ep_slot, uint64_t val, uint32_t gift_slot);
enum QkIpcErr qk_ipc_drop_reply(QkIpc *ipc, uint16_t srv, uint32_t ep_slot);
enum QkIpcErr qk_ipc_call_returned(QkIpc *ipc, uint16_t dom, bool *out_ok, uint64_t *out_val, uint32_t *out_gift_slot);

enum QkIpcErr qk_ipc_close_cap(QkIpc *ipc, uint16_t dom, uint32_t slot);
void qk_ipc_domain_died(QkIpc *ipc, uint16_t dom);
// One step of teardown, in the only order that keeps the books: each dying domain's
// capabilities are closed while its table still holds them, and only then may
// qk_domains_advance free the slot. Use this in place of qk_domains_advance.
bool qk_ipc_reap(QkIpc *ipc, uint16_t *out_finished);

// Watches a Signal for raises, or with a server capability an Endpoint: for calls
// arriving if `calls`, otherwise for its last sender going. A wake is an edge: take
// with try_recv until there is nothing.
enum QkIpcErr qk_ipc_watch(QkIpc *ipc, uint16_t dom, uint32_t ws_slot, uint32_t src_slot, uint64_t key, bool calls);
enum QkIpcErr qk_ipc_unwatch(QkIpc *ipc, uint16_t dom, uint32_t ws_slot, uint64_t key);
enum QkIpcErr qk_ipc_raise(QkIpc *ipc, uint16_t dom, uint32_t raiser_slot);
enum QkIpcErr qk_ipc_wait(QkIpc *ipc, uint16_t dom, uint32_t ws_slot, uint64_t deadline, bool *out_got, uint64_t *out_key);
enum QkIpcErr qk_ipc_wait_resume(QkIpc *ipc, uint16_t dom, bool *out_got, uint64_t *out_key);
enum QkIpcErr qk_ipc_wait_timeout(QkIpc *ipc, uint16_t dom);
