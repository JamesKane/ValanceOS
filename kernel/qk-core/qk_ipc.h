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

typedef struct {
    bool active;
    uint16_t from;
    uint16_t gen;
    uint64_t arg;
    bool has_gift;
    uint32_t gift_slot;
} QkCallMsg;

typedef struct {
    uint16_t server_dom;
    uint32_t senders;
    bool noticed_no_senders;
    bool server_gone; // The server cap was closed or died with its holder: every call is refused.
    QkCallMsg active;
    QkCallMsg queue[QK_MAX_DOMAINS];
} QkEndpointObj;

typedef struct {
    uint16_t owner_dom;
} QkSignalObj;

typedef struct {
    enum QkWatchKind kind;
    QkHandle source;
    uint64_t key;
    bool queued;
} QkWsMember;

typedef struct {
    uint16_t owner_dom;
    QkWsMember members[QK_WS_MAX_MEMBERS];
    uint64_t ready[QK_WS_MAX_READY];
    size_t ready_len;
} QkWaitSetObj;

typedef struct {
    enum QkObjKind kind;
    uint16_t gen;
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

bool qk_ipc_new_endpoint(QkIpc *ipc, uint16_t server_dom, QkHandle *out_ep);
bool qk_ipc_new_signal(QkIpc *ipc, uint16_t owner_dom, QkHandle *out_sig);
bool qk_ipc_new_waitset(QkIpc *ipc, uint16_t owner_dom, QkHandle *out_ws);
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

enum QkIpcErr qk_ipc_watch(QkIpc *ipc, uint16_t dom, uint32_t ws_slot, uint32_t src_slot, uint64_t key);
enum QkIpcErr qk_ipc_unwatch(QkIpc *ipc, uint16_t dom, uint32_t ws_slot, uint64_t key);
enum QkIpcErr qk_ipc_raise(QkIpc *ipc, uint16_t dom, uint32_t raiser_slot);
enum QkIpcErr qk_ipc_wait(QkIpc *ipc, uint16_t dom, uint32_t ws_slot, uint64_t deadline, bool *out_got, uint64_t *out_key);
enum QkIpcErr qk_ipc_wait_resume(QkIpc *ipc, uint16_t dom, bool *out_got, uint64_t *out_key);
enum QkIpcErr qk_ipc_wait_timeout(QkIpc *ipc, uint16_t dom);
