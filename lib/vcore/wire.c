// SPDX-License-Identifier: BSD-2-Clause
// CDS 6.4-6.7 wire format helpers.
#include "wire.h"

static inline void put_u16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
static inline void put_u32(uint8_t *p, uint32_t v) {
    put_u16(p, (uint16_t)v);
    put_u16(p + 2, (uint16_t)(v >> 16));
}
static inline void put_u64(uint8_t *p, uint64_t v) {
    put_u32(p, (uint32_t)v);
    put_u32(p + 4, (uint32_t)(v >> 32));
}
static inline uint16_t get_u16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static inline uint32_t get_u32(const uint8_t *p) {
    return (uint32_t)get_u16(p) | ((uint32_t)get_u16(p + 2) << 16);
}
static inline uint64_t get_u64(const uint8_t *p) {
    return (uint64_t)get_u32(p) | ((uint64_t)get_u32(p + 4) << 32);
}

void vc_header_encode(const VcHeader *h, uint8_t out[VC_HEADER_BYTES]) {
    put_u64(out + 0, h->object);
    put_u64(out + 8, h->call);
    put_u32(out + 16, h->size);
    put_u16(out + 20, h->opcode);
    out[22] = (uint8_t)((uint8_t)h->cls | (h->creates ? VC_WIRE_CREATES : 0u));
    out[23] = h->refs;
}

enum VcViolation vc_header_decode(const uint8_t b[VC_HEADER_BYTES], uint32_t max_msg, VcHeader *out) {
    uint32_t size = get_u32(b + 16);
    bool creates = (b[22] & VC_WIRE_CREATES) != 0;
    uint8_t raw = (uint8_t)(b[22] & (uint8_t)~VC_WIRE_CREATES);
    if (raw > (uint8_t)VC_CLASS_ACCUMULATE) return VC_VIOL_FRAME;
    enum VcClass cls = (enum VcClass)raw;
    // Only a Reliable message can make an object: the others may be replaced.
    if (creates && cls != VC_CLASS_RELIABLE) return VC_VIOL_FRAME;
    uint8_t refs = b[23];
    if ((size_t)size < VC_HEADER_BYTES + (size_t)refs * 4 || size > max_msg) {
        return VC_VIOL_FRAME;
    }
    if (out) {
        *out = (VcHeader){
            .object = get_u64(b + 0),
            .call = get_u64(b + 8),
            .size = size,
            .opcode = get_u16(b + 20),
            .cls = cls,
            .refs = refs,
            .creates = creates,
        };
    }
    return VC_VIOL_NONE;
}

VcCell vc_pack_cell(const uint8_t *b, size_t len) {
    VcCell c = {};
    for (size_t i = 0; i < 8; ++i) {
        uint8_t tmp[8] = {};
        size_t at = i * 8;
        if (at < len) {
            size_t n = len - at;
            if (n > 8) n = 8;
            for (size_t j = 0; j < n; ++j) tmp[j] = b[at + j];
        }
        c.w[i] = get_u64(tmp);
    }
    return c;
}

void vc_unpack_cell(const VcCell *c, uint8_t out[VC_CELL_BYTES]) {
    for (size_t i = 0; i < 8; ++i) {
        put_u64(out + i * 8, c->w[i]);
    }
}
