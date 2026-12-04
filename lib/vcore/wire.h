// SPDX-License-Identifier: BSD-2-Clause
// CDS 6.4-6.7 wire format on the ring. Freestanding C23.
#pragma once

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint64_t w[8];
} VcCell;

static constexpr size_t VC_CELL_BYTES = 64;
static constexpr size_t VC_HEADER_BYTES = 24;
static constexpr uint32_t VC_MAX_MESSAGE = 64 * 1024;

static constexpr uint16_t VC_OP_DESTROY = 0;
static constexpr uint16_t VC_OP_RESERVED = 0xfff0u;
static constexpr uint16_t VC_OP_RESET = 0xfffdu;
static constexpr uint16_t VC_OP_FAILED = 0xfffeu;
static constexpr uint16_t VC_OP_REPLY = 0xffffu;

// Set in the class byte of a message that makes an object, whose ID leads the body after
// the CapRefs. A receiver that discards one still knows the ID is spent (V-39).
static constexpr uint8_t VC_WIRE_CREATES = 0x80u;

enum VcClass : uint8_t {
    VC_CLASS_RELIABLE = 0,
    VC_CLASS_STATE = 1,
    VC_CLASS_ACCUMULATE = 2,
};

enum VcViolation : uint8_t {
    VC_VIOL_NONE = 0,
    VC_VIOL_RING,
    VC_VIOL_FRAME,
    VC_VIOL_ID,
    VC_VIOL_INVALID,
};

typedef struct {
    uint64_t object;
    uint64_t call;
    uint32_t size;
    uint16_t opcode;
    enum VcClass cls;
    uint8_t refs;
    bool creates;
} VcHeader;

void vc_header_encode(const VcHeader *h, uint8_t out[VC_HEADER_BYTES]);
enum VcViolation vc_header_decode(const uint8_t b[VC_HEADER_BYTES], uint32_t max_msg, VcHeader *out);

static inline uint32_t vc_cells_for(size_t bytes) {
    return (uint32_t)((bytes + VC_CELL_BYTES - 1) / VC_CELL_BYTES);
}

VcCell vc_pack_cell(const uint8_t *b, size_t len);
void vc_unpack_cell(const VcCell *c, uint8_t out[VC_CELL_BYTES]);
