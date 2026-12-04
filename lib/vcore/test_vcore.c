// SPDX-License-Identifier: BSD-2-Clause
// Unit tests for lib/vcore (wire, deposits, session state machine, timers).
#include "deposits.h"
#include "session.h"
#include "timers.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fails = 0;
#define CHECK(cond, ...) \
    do { \
        if (!(cond)) { \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
            fprintf(stderr, __VA_ARGS__); \
            fprintf(stderr, "\n"); \
            ++g_fails; \
        } \
    } while (0)

typedef struct {
    VcCell cells[64];
    uint32_t head;
    uint32_t len;
    uint32_t cap;
} MemRing;

typedef struct {
    MemRing *tx;
    MemRing *rx;
} PairEnd;

static uint32_t ring_cap(void *ctx) { return ((PairEnd *)ctx)->tx->cap; }
static enum VcViolation ring_room(void *ctx, uint32_t *out) {
    MemRing *tx = ((PairEnd *)ctx)->tx;
    *out = tx->cap - tx->len;
    return VC_VIOL_NONE;
}
static enum VcViolation ring_push(void *ctx, VcCell c) {
    MemRing *tx = ((PairEnd *)ctx)->tx;
    if (tx->len >= tx->cap) return VC_VIOL_RING;
    tx->cells[(tx->head + tx->len) % tx->cap] = c;
    ++tx->len;
    return VC_VIOL_NONE;
}
static enum VcViolation ring_pop(void *ctx, bool *has, VcCell *out) {
    MemRing *rx = ((PairEnd *)ctx)->rx;
    if (rx->len == 0) {
        *has = false;
        return VC_VIOL_NONE;
    }
    *out = rx->cells[rx->head];
    rx->head = (rx->head + 1) % rx->cap;
    --rx->len;
    *has = true;
    return VC_VIOL_NONE;
}

static void add_u32(uint8_t *dst, const uint8_t *src, size_t len) {
    if (len != 4) return;
    uint32_t a = 0, b = 0;
    memcpy(&a, dst, 4);
    memcpy(&b, src, 4);
    a += b;
    memcpy(dst, &a, 4);
}

static void test_deposits(void) {
    VcDeposits d = {};
    CHECK(vc_deposits_init(&d, 2, 100), "init");
    uint32_t r1 = 0, r2 = 0, r3 = 0;
    CHECK(vc_deposits_put(&d, 0xaa, 10, &r1) && r1 == 1, "put 1");
    CHECK(vc_deposits_put(&d, 0xbb, 20, &r2) && r2 == 2, "put 2");
    CHECK(!vc_deposits_put(&d, 0xcc, 30, &r3), "quota full");
    uint64_t cap = 0;
    CHECK(vc_deposits_take(&d, r1, &cap) && cap == 0xaa, "take 1");
    CHECK(!vc_deposits_take(&d, r1, &cap), "no double take");
    CHECK(vc_deposits_expire(&d, 119) == 0, "not expired yet");
    CHECK(vc_deposits_expire(&d, 120) == 1, "expired 1");
    CHECK(d.len == 0, "empty");
    vc_deposits_free(&d);
}

static void test_timers(void) {
    VcTimers t = {};
    CHECK(vc_timers_init(&t, 4), "init");
    uint64_t id1 = 0, id2 = 0, id3 = 0;
    CHECK(vc_timers_set(&t, 100, 50, 1, &id1), "set 1");
    CHECK(vc_timers_set(&t, 100, 10, 2, &id2), "set 2");
    CHECK(vc_timers_set(&t, 200, 0, 3, &id3), "set 3");
    uint64_t wb = 0;
    CHECK(vc_timers_wake_by(&t, &wb) && wb == 110, "wake_by coalesced");
    CHECK(vc_timers_due(&t, 99) == 0, "due 99");
    CHECK(vc_timers_due(&t, 100) == 2, "due 100");
    uint64_t k = 0;
    CHECK(vc_timers_take(&t, 100, &k) && k == 1, "fifo 1");
    CHECK(vc_timers_cancel(&t, id2), "cancel 2");
    CHECK(!vc_timers_cancel(&t, id2), "cancel 2 again");
    CHECK(!vc_timers_take(&t, 150, &k), "none at 150");
    CHECK(vc_timers_take(&t, 200, &k) && k == 3, "take 3");
    vc_timers_free(&t);
}

static void test_session(void) {
    MemRing c2s = { .cap = 16 }, s2c = { .cap = 16 };
    PairEnd ce = { .tx = &c2s, .rx = &s2c };
    PairEnd se = { .tx = &s2c, .rx = &c2s };
    VcCells cc = { .ctx = &ce, .capacity = ring_cap, .room = ring_room, .push = ring_push, .pop = ring_pop };
    VcCells sc = { .ctx = &se, .capacity = ring_cap, .room = ring_room, .push = ring_push, .pop = ring_pop };
    VcLimits lim = { .max_message = 256, .reliable = 4, .coalesced = 4, .calls = 2, .objects = 8 };

    VcSession cli = {}, srv = {};
    CHECK(vc_session_init(&cli, VC_SIDE_CLIENT, lim, cc), "init cli");
    CHECK(vc_session_init(&srv, VC_SIDE_SERVICE, lim, sc), "init srv");

    // Create + adopt + call + reply
    uint64_t obj = 0;
    uint8_t msg[3] = { 1, 2, 3 };
    CHECK(vc_session_create(&cli, 0, 10, nullptr, 0, msg, 3, &obj).kind == VC_OK && obj == 2, "create");
    uint64_t call_id = 0;
    CHECK(vc_session_call(&cli, obj, 11, nullptr, 0, msg, 3, &call_id).kind == VC_OK, "call");
    CHECK(vc_session_flush(&cli).kind == VC_OK, "flush cli");

    VcEvent ev = {};
    CHECK(vc_session_next(&srv, &ev).kind == VC_OK && ev.kind == VC_EV_REQUEST && ev.opcode == 10, "recv create");
    uint64_t new_id = 0;
    memcpy(&new_id, ev.body, 8);
    CHECK(new_id == 2 && vc_session_adopt(&srv, new_id).kind == VC_OK, "adopt");

    CHECK(vc_session_next(&srv, &ev).kind == VC_OK && ev.kind == VC_EV_REQUEST && ev.opcode == 11 && ev.call == call_id, "recv call");
    CHECK(vc_session_reply(&srv, obj, ev.call, VC_STATUS_OK, nullptr, 0, (const uint8_t *)"ok", 2).kind == VC_OK, "reply");
    CHECK(vc_session_flush(&srv).kind == VC_OK, "flush srv");

    CHECK(vc_session_next(&cli, &ev).kind == VC_OK && ev.kind == VC_EV_REPLY && ev.status_or_reason == VC_STATUS_OK && ev.body_len == 2, "recv reply");

    // State & Accumulate coalescing
    uint32_t v1 = 10, v2 = 25;
    CHECK(vc_session_state(&srv, obj, 20, 1, (const uint8_t *)&v1, 4).kind == VC_OK, "state 1");
    CHECK(vc_session_state(&srv, obj, 20, 1, (const uint8_t *)&v2, 4).kind == VC_OK, "state 2");
    CHECK(vc_session_accumulate(&srv, obj, 21, 1, (const uint8_t *)&v1, 4, add_u32).kind == VC_OK, "acc 1");
    CHECK(vc_session_accumulate(&srv, obj, 21, 1, (const uint8_t *)&v2, 4, add_u32).kind == VC_OK, "acc 2");
    CHECK(vc_session_flush(&srv).kind == VC_OK, "flush coalesced");

    CHECK(vc_session_next(&cli, &ev).kind == VC_OK && ev.kind == VC_EV_REQUEST && ev.opcode == 20, "recv state");
    uint32_t got = 0;
    memcpy(&got, ev.body, 4);
    CHECK(got == 25, "state latest value");
    CHECK(vc_session_next(&cli, &ev).kind == VC_OK && ev.kind == VC_EV_REQUEST && ev.opcode == 21, "recv acc");
    memcpy(&got, ev.body, 4);
    CHECK(got == 35, "acc sum");

    // Service overflow triggers Reset (4 fill queue, 5th drops them & sets reset_due)
    for (int i = 0; i < 5; ++i) {
        CHECK(vc_session_send(&srv, obj, 30, nullptr, 0, msg, 1).kind == VC_OK, "srv overflow send");
    }
    CHECK(vc_session_unresponsive(&srv), "reset_due");
    CHECK(vc_session_flush(&srv).kind == VC_OK, "flush reset");
    CHECK(vc_session_next(&cli, &ev).kind == VC_OK && ev.kind == VC_EV_RESET, "recv reset");

    // Destroy + benign race on call
    CHECK(vc_session_destroy(&cli, obj).kind == VC_OK, "destroy");
    CHECK(vc_session_flush(&cli).kind == VC_OK, "flush destroy");
    CHECK(vc_session_next(&srv, &ev).kind == VC_OK && ev.kind == VC_EV_DESTROYED && ev.object == obj, "recv destroy");

    vc_session_free(&cli);
    vc_session_free(&srv);
}

// Defects found in review of the C port, each held shut here.
static void test_limits(void) {
    MemRing c2s = { .cap = 16 }, s2c = { .cap = 16 };
    PairEnd ce = { .tx = &c2s, .rx = &s2c };
    VcCells cc = { .ctx = &ce, .capacity = ring_cap, .room = ring_room, .push = ring_push, .pop = ring_pop };

    // More slots than 16 bits can name is refused, not built with two names for one slot.
    VcLimits many = { .max_message = 64, .reliable = 65535, .coalesced = 2, .calls = 0, .objects = 1 };
    VcSession s = {};
    CHECK(!vc_session_init(&s, VC_SIDE_CLIENT, many, cc), "65537 slots refused");

    // A length that would wrap the size sum is too big, not copied.
    VcLimits lim = { .max_message = 256, .reliable = 4, .coalesced = 4, .calls = 2, .objects = 8 };
    CHECK(vc_session_init(&s, VC_SIDE_CLIENT, lim, cc), "init");
    uint8_t b[1] = { 0 };
    CHECK(vc_session_send(&s, 0, 1, nullptr, 0, b, SIZE_MAX - 8).kind == VC_ERR_TOO_BIG, "wrapping send length");
    CHECK(vc_session_state(&s, 0, 1, 7, b, 1).kind == VC_OK, "state queued");
    CHECK(vc_session_state(&s, 0, 1, 7, b, SIZE_MAX - 8).kind == VC_ERR_TOO_BIG, "wrapping state length");
    vc_session_free(&s);

    // A full queue refuses a destructor or a failure whole, so it can be asked again.
    VcLimits one = { .max_message = 64, .reliable = 1, .coalesced = 1, .calls = 1, .objects = 2 };
    CHECK(vc_session_init(&s, VC_SIDE_CLIENT, one, cc), "init");
    uint64_t obj = 0;
    CHECK(vc_session_create(&s, 0, 1, nullptr, 0, nullptr, 0, &obj).kind == VC_OK, "create fills the queue");
    CHECK(vc_session_destroy(&s, obj).kind == VC_ERR_WOULD_BLOCK, "destroy refused");
    CHECK(vc_session_fail(&s, obj, 3).kind == VC_ERR_WOULD_BLOCK, "fail refused");
    CHECK(vc_session_flush(&s).kind == VC_OK, "flush");
    CHECK(vc_session_send(&s, obj, 1, nullptr, 0, b, 1).kind == VC_OK, "and the object is as it was");
    CHECK(vc_session_flush(&s).kind == VC_OK, "flush again");
    CHECK(vc_session_destroy(&s, obj).kind == VC_OK, "destroy asked again");
    vc_session_free(&s);

    // A table that can't be allocated leaves nothing that looks usable.
    VcDeposits d = {};
    uint32_t ref = 0;
    CHECK(!vc_deposits_init(&d, SIZE_MAX / 2, 100), "impossible deposits refused");
    CHECK(!vc_deposits_put(&d, 1, 0, &ref), "and nothing can be put in them");
    VcTimers t = {};
    uint64_t id = 0;
    CHECK(!vc_timers_init(&t, SIZE_MAX / 2), "impossible timers refused");
    CHECK(!vc_timers_set(&t, 1, 0, 1, &id), "and none can be set");
}

// A creation as a peer might forge it: `lead` is the ID it claims to make.
static enum VcViolation forged_with(uint64_t parent, uint64_t lead, uint32_t size, uint8_t cls, uint16_t opcode, uint64_t call) {
    MemRing c2s = { .cap = 16 }, s2c = { .cap = 16 };
    PairEnd se = { .tx = &s2c, .rx = &c2s };
    VcCells sc = { .ctx = &se, .capacity = ring_cap, .room = ring_room, .push = ring_push, .pop = ring_pop };
    VcLimits lim = { .max_message = 64, .reliable = 2, .coalesced = 1, .calls = 1, .objects = 4 };
    VcSession s = {};
    CHECK(vc_session_init(&s, VC_SIDE_SERVICE, lim, sc), "init");
    // ID 2 is made honestly first, so that it's spent.
    uint8_t b[VC_CELL_BYTES] = {};
    VcHeader h = { .object = 0, .size = VC_HEADER_BYTES + 8, .opcode = 1, .cls = VC_CLASS_RELIABLE, .creates = true };
    vc_header_encode(&h, b);
    b[VC_HEADER_BYTES] = 2;
    c2s.cells[0] = vc_pack_cell(b, VC_CELL_BYTES);
    c2s.len = 1;
    VcEvent ev = {};
    CHECK(vc_session_next(&s, &ev).kind == VC_OK && ev.kind == VC_EV_REQUEST, "honest creation");
    CHECK(vc_session_adopt(&s, 2).kind == VC_OK, "adopted");

    h.object = parent;
    h.size = size;
    h.opcode = opcode;
    h.call = call;
    vc_header_encode(&h, b);
    b[22] = cls;
    for (size_t i = 0; i < 8; ++i) b[VC_HEADER_BYTES + i] = (uint8_t)(lead >> (i * 8));
    c2s.cells[c2s.head] = vc_pack_cell(b, VC_CELL_BYTES);
    c2s.len = 1;
    VcErr e = vc_session_next(&s, &ev);
    enum VcViolation v = e.kind == VC_ERR_CLOSED ? e.violation : VC_VIOL_NONE;
    vc_session_free(&s);
    return v;
}

static enum VcViolation forged(uint64_t parent, uint64_t lead, uint32_t size, uint8_t cls, uint16_t opcode) {
    return forged_with(parent, lead, size, cls, opcode, 0);
}

static enum VcViolation forged_call(uint64_t call) { return forged_with(0, 4, 32, VC_WIRE_CREATES, 1, call); }

// The creation mark (V-39). The search's peers are honest, so none of this is in it.
static void test_forged_creations(void) {
    uint8_t mark = VC_WIRE_CREATES;
    CHECK(forged(0, 4, 32, mark, 1) == VC_VIOL_NONE, "a sound one is taken");
    CHECK(forged(0, 2, 32, mark, 1) == VC_VIOL_ID, "an ID used twice");
    CHECK(forged(0, 5, 32, mark, 1) == VC_VIOL_ID, "an ID of the wrong side's");
    CHECK(forged(0, 0, 32, mark, 1) == VC_VIOL_ID, "the root, made");
    CHECK(forged(4, 4, 32, mark, 1) == VC_VIOL_ID, "made under itself");
    CHECK(forged(0, 4, 31, mark, 1) == VC_VIOL_INVALID, "no room for an ID");
    CHECK(forged(0, 4, 32, (uint8_t)(mark | VC_CLASS_STATE), 1) == VC_VIOL_FRAME, "a State message that makes");
    // Aimed at object 2, which is there: unmarked, each of these would be taken.
    CHECK(forged(2, 4, 32, mark, VC_OP_DESTROY) == VC_VIOL_INVALID, "a destructor that makes");
    CHECK(forged(2, 4, 32, mark, VC_OP_FAILED) == VC_VIOL_INVALID, "a reserved opcode that makes");
    CHECK(forged_call(7) == VC_VIOL_INVALID, "a creation that wants a reply");

    // Only the ID just announced can be adopted.
    MemRing a = { .cap = 16 }, z = { .cap = 16 };
    PairEnd se = { .tx = &z, .rx = &a };
    VcCells sc = { .ctx = &se, .capacity = ring_cap, .room = ring_room, .push = ring_push, .pop = ring_pop };
    VcLimits lim = { .max_message = 64, .reliable = 2, .coalesced = 1, .calls = 1, .objects = 4 };
    VcSession s = {};
    CHECK(vc_session_init(&s, VC_SIDE_SERVICE, lim, sc), "init");
    CHECK(vc_session_adopt(&s, 2).kind == VC_ERR_CLOSED, "nothing was announced");
    vc_session_free(&s);
    VcLimits none = lim;
    none.reliable = 0;
    CHECK(!vc_session_init(&s, VC_SIDE_SERVICE, none, sc), "no place for a refusal");
}

int main(void) {
    test_forged_creations();
    test_limits();
    test_deposits();
    test_timers();
    test_session();
    if (g_fails == 0) {
        printf("vcore: all tests passed\n");
        return 0;
    }
    fprintf(stderr, "vcore: %d failures\n", g_fails);
    return 1;
}
