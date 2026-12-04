// SPDX-License-Identifier: BSD-2-Clause
// CDS §6 session state machine: IDs, error tiers, lifetimes, event classes,
// bounded queues. Everything allocated in vc_session_init; zero allocation after.
#pragma once

#include "wire.h"

typedef struct {
    void *ctx;
    uint32_t (*capacity)(void *ctx);
    enum VcViolation (*room)(void *ctx, uint32_t *out);
    enum VcViolation (*push)(void *ctx, VcCell c);
    enum VcViolation (*pop)(void *ctx, bool *has_cell, VcCell *out);
} VcCells;

enum VcSide : uint8_t {
    VC_SIDE_CLIENT = 0,
    VC_SIDE_SERVICE = 1,
};

typedef struct {
    uint32_t max_message;
    uint16_t reliable;
    uint16_t coalesced;
    uint16_t calls;
    uint16_t objects;
} VcLimits;

enum VcErrKind : uint8_t {
    VC_OK = 0,
    VC_ERR_WOULD_BLOCK,
    VC_ERR_TOO_BIG,
    VC_ERR_GONE,
    VC_ERR_FAILED,
    VC_ERR_QUOTA,
    VC_ERR_NOT_OWNER,
    VC_ERR_CLOSED,
};

typedef struct {
    enum VcErrKind kind;
    uint16_t reason;
    enum VcViolation violation;
} VcErr;

static constexpr uint16_t VC_STATUS_OK = 0;
static constexpr uint16_t VC_STATUS_GONE = 1;
static constexpr uint16_t VC_STATUS_FAILED = 2;

enum VcEventKind : uint8_t {
    VC_EV_NONE = 0,
    VC_EV_REQUEST,
    VC_EV_REPLY,
    VC_EV_FAILED,
    VC_EV_DESTROYED,
    VC_EV_RESET,
    VC_EV_RELEASE,
};

typedef struct {
    enum VcEventKind kind;
    uint64_t object;
    uint64_t call;
    uint16_t opcode;
    uint16_t status_or_reason;
    enum VcClass cls;
    const uint8_t *refs;
    size_t refs_len;
    const uint8_t *body;
    size_t body_len;
} VcEvent;

typedef struct {
    uint64_t id;
    bool has_failed;
    uint16_t failed_reason;
} VcObject;

enum VcEntryKind : uint8_t {
    VC_ENT_REPLY = 0,
    VC_ENT_RELIABLE,
    VC_ENT_COALESCED,
    VC_ENT_LIFETIME, // Reliable, makes or ends an object, and is never dropped
};

typedef struct {
    enum VcEntryKind kind;
    enum VcClass cls;
    uint64_t object;
    uint16_t opcode;
    uint64_t key;
    uint8_t *bytes;
    size_t len;
} VcEntry;

typedef struct {
    enum VcSide side;
    VcLimits limits;
    VcCells ring;
    enum VcViolation closed;
    uint64_t next_id;
    uint64_t peer_high;
    uint64_t next_call;

    VcObject *objects;
    size_t objects_len;
    size_t objects_cap;

    uint64_t *pending;
    size_t pending_len;
    size_t pending_cap;
    uint16_t owed;
    uint64_t announced;  // the ID the creation just delivered makes, until it's adopted
    uint64_t refusal_id; // a refusal waiting for room: nothing more is read until it's queued
    uint16_t refusal_reason;

    VcEntry *slots;
    size_t total_slots;
    uint16_t *free_stack;
    size_t free_len;

    uint16_t *order_ring;
    size_t order_head;
    size_t order_len;

    uint16_t queued_reliable;
    uint16_t queued_coalesced;
    bool reset_due;

    uint8_t *rx;
    size_t rx_len;
    size_t rx_cap;
    uint32_t rx_need;
    bool rx_done;
    bool discarding;
} VcSession;

typedef void (*VcCombineFn)(uint8_t *dst, const uint8_t *src, size_t len);

bool vc_session_init(VcSession *s, enum VcSide side, VcLimits limits, VcCells ring);
void vc_session_free(VcSession *s);

// A creation, a destructor and a refusal are never dropped by overflow (CDS 6.15, V-38,
// V-40). With no room, create and destroy are refused with VC_ERR_WOULD_BLOCK and nothing
// changes. A refusal is held instead, and vc_session_next reads nothing until a flush has
// made room for it, so no later request is answered before it.
//
// vc_session_adopt takes only the ID of the creation vc_session_next last delivered.
VcErr vc_session_create(VcSession *s, uint64_t parent, uint16_t opcode,
                        const uint32_t *refs, size_t refs_len,
                        const uint8_t *body, size_t body_len, uint64_t *out_id);
VcErr vc_session_adopt(VcSession *s, uint64_t id);
VcErr vc_session_refuse(VcSession *s, uint64_t id, uint16_t reason);
VcErr vc_session_fail(VcSession *s, uint64_t id, uint16_t reason);
VcErr vc_session_destroy(VcSession *s, uint64_t id);
VcErr vc_session_send(VcSession *s, uint64_t object, uint16_t opcode,
                      const uint32_t *refs, size_t refs_len,
                      const uint8_t *body, size_t body_len);
VcErr vc_session_call(VcSession *s, uint64_t object, uint16_t opcode,
                      const uint32_t *refs, size_t refs_len,
                      const uint8_t *body, size_t body_len, uint64_t *out_call);
VcErr vc_session_reply(VcSession *s, uint64_t object, uint64_t call, uint16_t status,
                       const uint32_t *refs, size_t refs_len,
                       const uint8_t *body, size_t body_len);
VcErr vc_session_state(VcSession *s, uint64_t object, uint16_t opcode, uint64_t key,
                       const uint8_t *body, size_t body_len);
VcErr vc_session_accumulate(VcSession *s, uint64_t object, uint16_t opcode, uint64_t key,
                            const uint8_t *body, size_t body_len, VcCombineFn combine);
VcErr vc_session_flush(VcSession *s);
VcErr vc_session_next(VcSession *s, VcEvent *out);

bool vc_session_unresponsive(const VcSession *s);
uint32_t vc_session_need(const VcSession *s);
bool vc_session_backlog(const VcSession *s);
