// SPDX-License-Identifier: BSD-2-Clause
// CDS §6 session state machine implementation.
#include "session.h"
#include <stdlib.h>
#include <string.h>

static VcErr err_ok(void) { return (VcErr){ .kind = VC_OK }; }
static VcErr err_simple(enum VcErrKind k) { return (VcErr){ .kind = k }; }
static VcErr err_failed(uint16_t r) { return (VcErr){ .kind = VC_ERR_FAILED, .reason = r }; }
static VcErr err_closed(enum VcViolation v) { return (VcErr){ .kind = VC_ERR_CLOSED, .violation = v }; }

static enum VcViolation session_close(VcSession *s, enum VcViolation v) {
    if (s->closed == VC_VIOL_NONE) s->closed = v;
    return s->closed;
}

static VcErr session_live(const VcSession *s) {
    if (s->closed != VC_VIOL_NONE) return err_closed(s->closed);
    return err_ok();
}

static bool is_mine(const VcSession *s, uint64_t id) {
    return ((id & 1ULL) == 0) == (s->side == VC_SIDE_CLIENT);
}

static bool find_object(const VcSession *s, uint64_t id, size_t *out_idx) {
    size_t lo = 0, hi = s->objects_len;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (s->objects[mid].id < id) lo = mid + 1;
        else if (s->objects[mid].id > id) hi = mid;
        else {
            *out_idx = mid;
            return true;
        }
    }
    *out_idx = lo;
    return false;
}

static VcErr insert_object(VcSession *s, uint64_t id) {
    if (s->objects_len > (size_t)s->limits.objects) return err_simple(VC_ERR_QUOTA);
    size_t idx = 0;
    if (!find_object(s, id, &idx)) {
        for (size_t i = s->objects_len; i > idx; --i) s->objects[i] = s->objects[i - 1];
        s->objects[idx] = (VcObject){ .id = id };
        ++s->objects_len;
    }
    return err_ok();
}

static void remove_object(VcSession *s, size_t idx) {
    for (size_t i = idx; i + 1 < s->objects_len; ++i) s->objects[i] = s->objects[i + 1];
    --s->objects_len;
}

static VcErr session_usable(const VcSession *s, uint64_t object) {
    VcErr e = session_live(s);
    if (e.kind != VC_OK) return e;
    size_t idx = 0;
    if (!find_object(s, object, &idx)) return err_simple(VC_ERR_GONE);
    if (s->objects[idx].has_failed) return err_failed(s->objects[idx].failed_reason);
    return err_ok();
}

static void order_push(VcSession *s, uint16_t slot) {
    size_t tail = (s->order_head + s->order_len) % s->total_slots;
    s->order_ring[tail] = slot;
    ++s->order_len;
}

static uint16_t order_pop(VcSession *s) {
    uint16_t v = s->order_ring[s->order_head];
    s->order_head = (s->order_head + 1) % s->total_slots;
    --s->order_len;
    return v;
}

bool vc_session_init(VcSession *s, enum VcSide side, VcLimits limits, VcCells ring) {
    *s = (VcSession){};
    if (limits.max_message > VC_MAX_MESSAGE || limits.max_message < VC_HEADER_BYTES) return false;
    // A refusal waits for a Reliable place, so there has to be one.
    if (limits.reliable == 0) return false;
    if (vc_cells_for(limits.max_message) > ring.capacity(ring.ctx)) return false;

    size_t total = (size_t)limits.reliable + (size_t)limits.coalesced + (size_t)limits.calls;
    // Slots are named by 16-bit numbers. More than that and two names meet.
    if (total > (size_t)UINT16_MAX + 1) return false;
    s->side = side;
    s->limits = limits;
    s->ring = ring;
    s->next_id = (side == VC_SIDE_CLIENT) ? 2ULL : 1ULL;
    s->next_call = 1ULL;
    s->total_slots = total;

    s->objects_cap = (size_t)limits.objects + 1;
    s->objects = calloc(s->objects_cap, sizeof(VcObject));
    s->pending_cap = limits.calls;
    s->pending = limits.calls ? calloc(limits.calls, sizeof(uint64_t)) : nullptr;
    s->slots = total ? calloc(total, sizeof(VcEntry)) : nullptr;
    s->free_stack = total ? calloc(total, sizeof(uint16_t)) : nullptr;
    s->order_ring = total ? calloc(total, sizeof(uint16_t)) : nullptr;
    s->rx_cap = (size_t)vc_cells_for(limits.max_message) * VC_CELL_BYTES;
    s->rx = calloc(s->rx_cap, 1);

    if (!s->objects || (limits.calls && !s->pending) ||
        (total && (!s->slots || !s->free_stack || !s->order_ring)) || !s->rx) {
        vc_session_free(s);
        return false;
    }

    for (size_t i = 0; i < total; ++i) {
        s->slots[i].bytes = calloc(limits.max_message, 1);
        if (!s->slots[i].bytes) {
            vc_session_free(s);
            return false;
        }
        s->free_stack[i] = (uint16_t)(total - 1 - i);
    }
    s->free_len = total;
    s->objects[0] = (VcObject){ .id = 0 };
    s->objects_len = 1;
    return true;
}

void vc_session_free(VcSession *s) {
    if (s->slots) {
        for (size_t i = 0; i < s->total_slots; ++i) free(s->slots[i].bytes);
    }
    free(s->slots);
    free(s->free_stack);
    free(s->order_ring);
    free(s->objects);
    free(s->pending);
    free(s->rx);
    *s = (VcSession){};
}

static void send_refusal(VcSession *s);

static VcErr session_overflow(VcSession *s) {
    if (s->side == VC_SIDE_CLIENT) return err_simple(VC_ERR_WOULD_BLOCK);
    s->reset_due = true;
    size_t n = s->order_len;
    for (size_t k = 0; k < n; ++k) {
        uint16_t idx = order_pop(s);
        if (s->slots[idx].kind == VC_ENT_RELIABLE) {
            s->slots[idx].len = 0;
            s->free_stack[s->free_len++] = idx;
            --s->queued_reliable;
        } else {
            order_push(s, idx);
        }
    }
    // Dropping makes room as sending does, and nothing else may come along to send.
    send_refusal(s);
    return err_ok();
}

static VcErr enqueue2(VcSession *s, enum VcEntryKind kind, enum VcClass cls,
                      uint64_t object, uint16_t opcode, uint64_t key, uint64_t call,
                      const uint32_t *refs, size_t refs_len,
                      const uint8_t *head, size_t head_len,
                      const uint8_t *body, size_t body_len) {
    VcErr e = session_live(s);
    if (e.kind != VC_OK) return e;
    if (refs_len > UINT8_MAX) return err_simple(VC_ERR_TOO_BIG);
    // Each length is held to the limit before they are summed, so the sum can't wrap.
    size_t max = s->limits.max_message;
    if (head_len > max || body_len > max) return err_simple(VC_ERR_TOO_BIG);
    size_t size = VC_HEADER_BYTES + refs_len * 4 + head_len + body_len;
    if (size > max) return err_simple(VC_ERR_TOO_BIG);

    // A message that makes or ends an object can't be given up: the peer would meet an ID
    // it never heard of, or keep an object that's gone. With no room it's refused whole.
    if (kind == VC_ENT_LIFETIME && s->queued_reliable >= s->limits.reliable) {
        return err_simple(VC_ERR_WOULD_BLOCK);
    }
    if (kind == VC_ENT_RELIABLE && s->queued_reliable >= s->limits.reliable) {
        return session_overflow(s);
    }
    if (kind == VC_ENT_COALESCED && s->queued_coalesced >= s->limits.coalesced) {
        return err_simple(VC_ERR_QUOTA);
    }
    if (s->free_len == 0) {
        if (kind == VC_ENT_REPLY || kind == VC_ENT_LIFETIME) return err_simple(VC_ERR_WOULD_BLOCK);
        return session_overflow(s);
    }

    uint16_t idx = s->free_stack[--s->free_len];
    VcEntry *ent = &s->slots[idx];
    ent->kind = kind;
    ent->cls = cls;
    ent->object = object;
    ent->opcode = opcode;
    ent->key = key;

    VcHeader h = {
        .object = object,
        .call = call,
        .size = (uint32_t)size,
        .opcode = opcode,
        .cls = cls,
        .refs = (uint8_t)refs_len,
    };
    vc_header_encode(&h, ent->bytes);
    size_t pos = VC_HEADER_BYTES;
    for (size_t i = 0; i < refs_len; ++i) {
        uint32_t r = refs[i];
        ent->bytes[pos++] = (uint8_t)r;
        ent->bytes[pos++] = (uint8_t)(r >> 8);
        ent->bytes[pos++] = (uint8_t)(r >> 16);
        ent->bytes[pos++] = (uint8_t)(r >> 24);
    }
    if (head_len > 0) {
        memcpy(ent->bytes + pos, head, head_len);
        pos += head_len;
    }
    if (body_len > 0) {
        memcpy(ent->bytes + pos, body, body_len);
        pos += body_len;
    }
    ent->len = pos;

    order_push(s, idx);
    if (kind == VC_ENT_RELIABLE || kind == VC_ENT_LIFETIME) ++s->queued_reliable;
    else if (kind == VC_ENT_COALESCED) ++s->queued_coalesced;
    return err_ok();
}

VcErr vc_session_create(VcSession *s, uint64_t parent, uint16_t opcode,
                        const uint32_t *refs, size_t refs_len,
                        const uint8_t *body, size_t body_len, uint64_t *out_id) {
    VcErr e = session_usable(s, parent);
    if (e.kind != VC_OK) return e;
    uint64_t id = s->next_id;
    e = insert_object(s, id);
    if (e.kind != VC_OK) return e;
    uint8_t id_le[8];
    for (size_t i = 0; i < 8; ++i) id_le[i] = (uint8_t)(id >> (i * 8));
    e = enqueue2(s, VC_ENT_LIFETIME, VC_CLASS_RELIABLE, parent, opcode, 0, 0,
                 refs, refs_len, id_le, 8, body, body_len);
    if (e.kind != VC_OK) {
        size_t idx = 0;
        if (find_object(s, id, &idx)) remove_object(s, idx);
        return e;
    }
    // A creation is never dropped or overflowed, so it's the entry queued last.
    s->slots[s->order_ring[(s->order_head + s->order_len - 1) % s->total_slots]].bytes[22] |= VC_WIRE_CREATES;
    s->next_id += 2;
    if (out_id) *out_id = id;
    return err_ok();
}

VcErr vc_session_adopt(VcSession *s, uint64_t id) {
    VcErr e = session_live(s);
    if (e.kind != VC_OK) return e;
    // The ID was counted when its creation was read, whatever happens to it here.
    if (id == 0 || id != s->announced) {
        return err_closed(session_close(s, VC_VIOL_ID));
    }
    s->announced = 0;
    return insert_object(s, id);
}

static VcErr notify_failed(VcSession *s, enum VcEntryKind kind, uint64_t id, uint16_t reason) {
    uint8_t r[2] = { (uint8_t)reason, (uint8_t)(reason >> 8) };
    return enqueue2(s, kind, VC_CLASS_RELIABLE, id, VC_OP_FAILED, 0, 0,
                    nullptr, 0, nullptr, 0, r, 2);
}

// Queues the refusal being held, if there is one and there's room.
static void send_refusal(VcSession *s) {
    if (s->refusal_id == 0) return;
    if (notify_failed(s, VC_ENT_LIFETIME, s->refusal_id, s->refusal_reason).kind == VC_OK) s->refusal_id = 0;
}

VcErr vc_session_refuse(VcSession *s, uint64_t id, uint16_t reason) {
    VcErr e = session_live(s);
    if (e.kind != VC_OK) return e;
    if (id == 0 || is_mine(s, id)) return err_simple(VC_ERR_NOT_OWNER);
    // One is held at most: nothing more is read, so nothing more can need refusing.
    if (s->refusal_id != 0) return err_simple(VC_ERR_WOULD_BLOCK);
    s->refusal_id = id;
    s->refusal_reason = reason;
    send_refusal(s);
    return err_ok();
}

VcErr vc_session_fail(VcSession *s, uint64_t id, uint16_t reason) {
    VcErr e = session_live(s);
    if (e.kind != VC_OK) return e;
    size_t idx = 0;
    if (!find_object(s, id, &idx)) return err_simple(VC_ERR_GONE);
    // Refused for room, nothing has happened: the caller can ask again.
    e = notify_failed(s, VC_ENT_RELIABLE, id, reason);
    if (e.kind != VC_OK) return e;
    s->objects[idx].has_failed = true;
    s->objects[idx].failed_reason = reason;
    return e;
}

VcErr vc_session_destroy(VcSession *s, uint64_t id) {
    VcErr e = session_live(s);
    if (e.kind != VC_OK) return e;
    if (!is_mine(s, id) || id == 0) return err_simple(VC_ERR_NOT_OWNER);
    size_t idx = 0;
    if (!find_object(s, id, &idx)) return err_simple(VC_ERR_GONE);
    // Removed only once the peer is sure to hear of it, or a full queue would lose
    // the destructor and a second try would find nothing to destroy.
    e = enqueue2(s, VC_ENT_LIFETIME, VC_CLASS_RELIABLE, id, VC_OP_DESTROY, 0, 0,
                 nullptr, 0, nullptr, 0, nullptr, 0);
    if (e.kind != VC_OK) return e;
    remove_object(s, idx);
    return e;
}

VcErr vc_session_send(VcSession *s, uint64_t object, uint16_t opcode,
                      const uint32_t *refs, size_t refs_len,
                      const uint8_t *body, size_t body_len) {
    VcErr e = session_usable(s, object);
    if (e.kind != VC_OK) return e;
    return enqueue2(s, VC_ENT_RELIABLE, VC_CLASS_RELIABLE, object, opcode, 0, 0,
                    refs, refs_len, nullptr, 0, body, body_len);
}

VcErr vc_session_call(VcSession *s, uint64_t object, uint16_t opcode,
                      const uint32_t *refs, size_t refs_len,
                      const uint8_t *body, size_t body_len, uint64_t *out_call) {
    VcErr e = session_usable(s, object);
    if (e.kind != VC_OK) return e;
    if (s->pending_len >= s->limits.calls) return err_simple(VC_ERR_WOULD_BLOCK);
    uint64_t call = s->next_call;
    e = enqueue2(s, VC_ENT_RELIABLE, VC_CLASS_RELIABLE, object, opcode, 0, call,
                 refs, refs_len, nullptr, 0, body, body_len);
    if (e.kind != VC_OK) return e;
    ++s->next_call;
    s->pending[s->pending_len++] = call;
    if (out_call) *out_call = call;
    return err_ok();
}

VcErr vc_session_reply(VcSession *s, uint64_t object, uint64_t call, uint16_t status,
                       const uint32_t *refs, size_t refs_len,
                       const uint8_t *body, size_t body_len) {
    VcErr e = session_live(s);
    if (e.kind != VC_OK) return e;
    uint8_t head[2] = { (uint8_t)status, (uint8_t)(status >> 8) };
    return enqueue2(s, VC_ENT_REPLY, VC_CLASS_RELIABLE, object, VC_OP_REPLY, 0, call,
                    refs, refs_len, head, 2, body, body_len);
}

static bool find_queued(const VcSession *s, enum VcClass cls, uint64_t object, uint16_t opcode, uint64_t key, size_t *out_slot) {
    for (size_t k = 0; k < s->order_len; ++k) {
        uint16_t slot = s->order_ring[(s->order_head + k) % s->total_slots];
        const VcEntry *e = &s->slots[slot];
        if (e->kind == VC_ENT_COALESCED && e->cls == cls && e->object == object && e->opcode == opcode && e->key == key) {
            *out_slot = slot;
            return true;
        }
    }
    return false;
}

VcErr vc_session_state(VcSession *s, uint64_t object, uint16_t opcode, uint64_t key,
                       const uint8_t *body, size_t body_len) {
    VcErr e = session_usable(s, object);
    if (e.kind != VC_OK) return e;
    size_t slot = 0;
    if (find_queued(s, VC_CLASS_STATE, object, opcode, key, &slot)) {
        if (body_len > s->limits.max_message) return err_simple(VC_ERR_TOO_BIG);
        size_t size = VC_HEADER_BYTES + body_len;
        if (size > s->limits.max_message) return err_simple(VC_ERR_TOO_BIG);
        VcEntry *ent = &s->slots[slot];
        VcHeader h = { .object = object, .call = 0, .size = (uint32_t)size, .opcode = opcode, .cls = VC_CLASS_STATE, .refs = 0 };
        vc_header_encode(&h, ent->bytes);
        if (body_len > 0) memcpy(ent->bytes + VC_HEADER_BYTES, body, body_len);
        ent->len = size;
        return err_ok();
    }
    return enqueue2(s, VC_ENT_COALESCED, VC_CLASS_STATE, object, opcode, key, 0,
                    nullptr, 0, nullptr, 0, body, body_len);
}

VcErr vc_session_accumulate(VcSession *s, uint64_t object, uint16_t opcode, uint64_t key,
                            const uint8_t *body, size_t body_len, VcCombineFn combine) {
    VcErr e = session_usable(s, object);
    if (e.kind != VC_OK) return e;
    size_t slot = 0;
    if (find_queued(s, VC_CLASS_ACCUMULATE, object, opcode, key, &slot)) {
        VcEntry *ent = &s->slots[slot];
        if (ent->len != VC_HEADER_BYTES + body_len) return err_simple(VC_ERR_TOO_BIG);
        combine(ent->bytes + VC_HEADER_BYTES, body, body_len);
        return err_ok();
    }
    return enqueue2(s, VC_ENT_COALESCED, VC_CLASS_ACCUMULATE, object, opcode, key, 0,
                    nullptr, 0, nullptr, 0, body, body_len);
}

VcErr vc_session_flush(VcSession *s) {
    VcErr e = session_live(s);
    if (e.kind != VC_OK) return e;
    while (s->order_len > 0) {
        uint16_t slot = s->order_ring[s->order_head];
        VcEntry *ent = &s->slots[slot];
        uint32_t need = vc_cells_for(ent->len);
        uint32_t room = 0;
        enum VcViolation v = s->ring.room(s->ring.ctx, &room);
        if (v != VC_VIOL_NONE) return err_closed(session_close(s, v));
        if (room < need) return err_ok();

        for (size_t off = 0; off < ent->len; off += VC_CELL_BYTES) {
            size_t chunk = ent->len - off;
            if (chunk > VC_CELL_BYTES) chunk = VC_CELL_BYTES;
            v = s->ring.push(s->ring.ctx, vc_pack_cell(ent->bytes + off, chunk));
            if (v != VC_VIOL_NONE) return err_closed(session_close(s, v));
        }
        (void)order_pop(s);
        ent->len = 0;
        switch (ent->kind) {
        case VC_ENT_RELIABLE:
        case VC_ENT_LIFETIME: --s->queued_reliable; break;
        case VC_ENT_COALESCED: --s->queued_coalesced; break;
        case VC_ENT_REPLY:
            if (s->owed > 0) --s->owed;
            break;
        }
        s->free_stack[s->free_len++] = slot;
        send_refusal(s);
    }
    if (s->reset_due) {
        uint8_t b[VC_HEADER_BYTES] = {};
        VcHeader h = { .object = 0, .call = 0, .size = VC_HEADER_BYTES, .opcode = VC_OP_RESET, .cls = VC_CLASS_RELIABLE, .refs = 0 };
        vc_header_encode(&h, b);
        uint32_t room = 0;
        enum VcViolation v = s->ring.room(s->ring.ctx, &room);
        if (v != VC_VIOL_NONE) return err_closed(session_close(s, v));
        if (room >= 1) {
            v = s->ring.push(s->ring.ctx, vc_pack_cell(b, VC_HEADER_BYTES));
            if (v != VC_VIOL_NONE) return err_closed(session_close(s, v));
            s->reset_due = false;
        }
    }
    return err_ok();
}

// The status a request on a failed object is answered with.
static uint16_t failed_status(uint16_t reason) {
    uint32_t st = (uint32_t)VC_STATUS_FAILED + (uint32_t)reason;
    return st > UINT16_MAX ? UINT16_MAX : (uint16_t)st;
}

static enum VcViolation rx_fill(VcSession *s, bool *complete) {
    while (true) {
        bool has = false;
        VcCell c = {};
        enum VcViolation v = s->ring.pop(s->ring.ctx, &has, &c);
        if (v != VC_VIOL_NONE) return v;
        if (!has) {
            *complete = false;
            return VC_VIOL_NONE;
        }
        uint8_t b[VC_CELL_BYTES];
        vc_unpack_cell(&c, b);
        if (s->rx_len == 0) {
            VcHeader h = {};
            v = vc_header_decode(b, s->limits.max_message, &h);
            if (v != VC_VIOL_NONE) return v;
            s->rx_need = h.size;
        }
        memcpy(s->rx + s->rx_len, b, VC_CELL_BYTES);
        s->rx_len += VC_CELL_BYTES;
        if (s->rx_len >= s->rx_need) {
            *complete = true;
            return VC_VIOL_NONE;
        }
    }
}

VcErr vc_session_next(VcSession *s, VcEvent *out) {
    *out = (VcEvent){ .kind = VC_EV_NONE };
    VcErr e = session_live(s);
    if (e.kind != VC_OK) return e;

    VcHeader h = {};
    while (true) {
        if (s->rx_done) {
            s->rx_len = 0;
            s->rx_need = 0;
            s->rx_done = false;
        }
        s->discarding = false;
        s->announced = 0;
        // A held refusal goes ahead of the answer to anything sent after what it refused.
        if (s->refusal_id != 0) return err_ok();
        bool complete = false;
        enum VcViolation v = rx_fill(s, &complete);
        if (v != VC_VIOL_NONE) return err_closed(session_close(s, v));
        if (!complete) return err_ok();
        s->rx_done = true;

        v = vc_header_decode(s->rx, s->limits.max_message, &h);
        if (v != VC_VIOL_NONE) return err_closed(session_close(s, v));

        size_t body_len = (size_t)h.size - VC_HEADER_BYTES - (size_t)h.refs * 4;
        if (h.creates && (h.opcode == VC_OP_DESTROY || h.opcode >= VC_OP_RESERVED)) {
            return err_closed(session_close(s, VC_VIOL_INVALID));
        }
        if (h.opcode == VC_OP_REPLY) {
            size_t found = s->pending_len;
            for (size_t i = 0; i < s->pending_len; ++i) {
                if (s->pending[i] == h.call) {
                    found = i;
                    break;
                }
            }
            if (found == s->pending_len || body_len < 2) return err_closed(session_close(s, VC_VIOL_INVALID));
            s->pending[found] = s->pending[--s->pending_len];
            break;
        } else if (h.opcode == VC_OP_RESET) {
            break;
        } else if (h.opcode == VC_OP_FAILED) {
            if (body_len < 2) return err_closed(session_close(s, VC_VIOL_INVALID));
            uint16_t reason = (uint16_t)((uint16_t)s->rx[VC_HEADER_BYTES] | ((uint16_t)s->rx[VC_HEADER_BYTES + 1] << 8));
            size_t idx = 0;
            if (find_object(s, h.object, &idx)) {
                s->objects[idx].has_failed = true;
                s->objects[idx].failed_reason = reason;
                break;
            }
            continue;
        } else if (h.opcode == VC_OP_DESTROY) {
            if (is_mine(s, h.object) || h.object == 0) return err_closed(session_close(s, VC_VIOL_INVALID));
            if (h.object > s->peer_high) return err_closed(session_close(s, VC_VIOL_ID));
            size_t idx = 0;
            if (find_object(s, h.object, &idx)) {
                remove_object(s, idx);
                break;
            }
            continue;
        } else if (h.opcode >= VC_OP_RESERVED) {
            return err_closed(session_close(s, VC_VIOL_INVALID));
        } else {
            uint64_t id = h.object;
            uint64_t made = 0;
            if (h.creates) {
                if (h.call != 0 || body_len < 8) return err_closed(session_close(s, VC_VIOL_INVALID));
                const uint8_t *lead = s->rx + VC_HEADER_BYTES + (size_t)h.refs * 4;
                for (size_t i = 0; i < 8; ++i) made |= (uint64_t)lead[i] << (i * 8);
                // The root, 0, is never above the mark.
                if (is_mine(s, made) || made <= s->peer_high) return err_closed(session_close(s, VC_VIOL_ID));
            }
            if (id != 0) {
                if (is_mine(s, id)) {
                    if (id >= s->next_id) return err_closed(session_close(s, VC_VIOL_ID));
                } else if (id > s->peer_high) {
                    return err_closed(session_close(s, VC_VIOL_ID));
                }
            }
            if (h.call != 0) {
                if (s->owed >= s->limits.calls) return err_closed(session_close(s, VC_VIOL_INVALID));
                ++s->owed;
            }
            // The ID is spent from here, whether or not anyone is told of the object.
            if (h.creates) s->peer_high = made;
            size_t idx = 0;
            uint16_t status = VC_STATUS_GONE;
            bool deliver = false;
            if (find_object(s, id, &idx)) {
                if (s->objects[idx].has_failed) {
                    status = failed_status(s->objects[idx].failed_reason);
                    // What would have been made under it fails for the same reason (CDS 6.10).
                    if (h.creates) {
                        s->refusal_id = made;
                        s->refusal_reason = s->objects[idx].failed_reason;
                        send_refusal(s);
                    }
                } else {
                    deliver = true;
                }
            }
            if (deliver) {
                s->announced = made;
                break;
            }
            if (h.call != 0) {
                e = vc_session_reply(s, id, h.call, status, nullptr, 0, nullptr, 0);
                if (e.kind != VC_OK) return e;
            }
            if (h.refs == 0) continue;
            s->discarding = true;
            break;
        }
    }

    size_t refs_end = VC_HEADER_BYTES + (size_t)h.refs * 4;
    const uint8_t *refs = s->rx + VC_HEADER_BYTES;
    const uint8_t *body = s->rx + refs_end;
    size_t body_len = (size_t)h.size - refs_end;

    if (h.opcode == VC_OP_REPLY) {
        uint16_t status = (uint16_t)((uint16_t)body[0] | ((uint16_t)body[1] << 8));
        // A peer that refused an object kept nothing of it, and can only say it isn't there.
        // The reason is here, from the notice that came first (CDS 6.10, V-40).
        size_t idx = 0;
        if (status == VC_STATUS_GONE && find_object(s, h.object, &idx) && s->objects[idx].has_failed) {
            status = failed_status(s->objects[idx].failed_reason);
        }
        *out = (VcEvent){
            .kind = VC_EV_REPLY,
            .call = h.call,
            .status_or_reason = status,
            .refs = refs,
            .refs_len = (size_t)h.refs * 4,
            .body = body + 2,
            .body_len = body_len - 2,
        };
    } else if (h.opcode == VC_OP_FAILED) {
        *out = (VcEvent){
            .kind = VC_EV_FAILED,
            .object = h.object,
            .status_or_reason = (uint16_t)((uint16_t)body[0] | ((uint16_t)body[1] << 8)),
        };
    } else if (h.opcode == VC_OP_DESTROY) {
        *out = (VcEvent){ .kind = VC_EV_DESTROYED, .object = h.object };
    } else if (h.opcode == VC_OP_RESET) {
        *out = (VcEvent){ .kind = VC_EV_RESET };
    } else if (s->discarding) {
        *out = (VcEvent){ .kind = VC_EV_RELEASE, .refs = refs, .refs_len = (size_t)h.refs * 4 };
    } else {
        *out = (VcEvent){
            .kind = VC_EV_REQUEST,
            .object = h.object,
            .call = h.call,
            .opcode = h.opcode,
            .cls = h.cls,
            .refs = refs,
            .refs_len = (size_t)h.refs * 4,
            .body = body,
            .body_len = body_len,
        };
    }
    return err_ok();
}

bool vc_session_unresponsive(const VcSession *s) { return s->reset_due; }

uint32_t vc_session_need(const VcSession *s) {
    if (s->order_len > 0) {
        uint16_t slot = s->order_ring[s->order_head];
        return vc_cells_for(s->slots[slot].len);
    }
    return s->reset_due ? 1u : 0u;
}

bool vc_session_backlog(const VcSession *s) {
    return s->order_len > 0 || s->reset_due;
}
