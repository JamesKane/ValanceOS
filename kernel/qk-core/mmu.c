// SPDX-License-Identifier: BSD-2-Clause
// AArch64 Stage 1 page tables (4 KiB pages, 48-bit VA).
#include "qk_core.h"

static constexpr uint64_t VALID = 1ULL;
static constexpr uint64_t TABLE = 1ULL << 1;
static constexpr uint64_t PAGE_BIT = 1ULL << 1;
static constexpr uint64_t ATTR_DEVICE = 1ULL << 2;
static constexpr uint64_t AP_EL0 = 1ULL << 6;
static constexpr uint64_t AP_RO = 1ULL << 7;
static constexpr uint64_t INNER = 3ULL << 8;
static constexpr uint64_t AF = 1ULL << 10;
static constexpr uint64_t PXN = 1ULL << 53;
static constexpr uint64_t UXN = 1ULL << 54;
static constexpr uint64_t ADDR = 0x0000'ffff'ffff'f000ULL;

uint64_t qk_mmu_entry(uint64_t pa, enum QkAccess a) {
    uint64_t flags = 0;
    switch (a) {
    case QK_ACCESS_KERNEL_RX: flags = AP_RO | UXN; break;
    case QK_ACCESS_KERNEL_RO: flags = AP_RO | UXN | PXN; break;
    case QK_ACCESS_KERNEL_RW: flags = UXN | PXN; break;
    case QK_ACCESS_DEVICE:    flags = ATTR_DEVICE | UXN | PXN; break;
    case QK_ACCESS_USER_RX:   flags = AP_EL0 | AP_RO | PXN; break;
    case QK_ACCESS_USER_RO:   flags = AP_EL0 | AP_RO | UXN | PXN; break;
    case QK_ACCESS_USER_RW:   flags = AP_EL0 | UXN | PXN; break;
    }
    return pa | flags | VALID | PAGE_BIT | AF | (a == QK_ACCESS_DEVICE ? 0ULL : INNER);
}

static inline size_t tbl_index(uint64_t va, unsigned level) {
    return (size_t)((va >> (39u - 9u * level)) & 511u);
}

enum QkMmuErr qk_mmu_new_root(const QkPhys *phys, QkFrames *frames, uint64_t *out_root) {
    uint64_t t = 0;
    if (!qk_frames_take(frames, &t)) return QK_MMU_MEMORY;
    phys->zero(phys->ctx, t);
    *out_root = t;
    return QK_MMU_OK;
}

enum QkMmuErr qk_mmu_map(uint64_t root, uint64_t va, uint64_t pa, enum QkAccess a,
                         const QkPhys *phys, QkFrames *frames) {
    if ((va % QK_PAGE) != 0 || (pa % QK_PAGE) != 0) return QK_MMU_UNALIGNED;
    if ((va >> 48) != 0 || (pa & ~ADDR) != 0) return QK_MMU_OUT_OF_RANGE;
    uint64_t table = root;
    for (unsigned level = 0; level < 3; ++level) {
        size_t i = tbl_index(va, level);
        uint64_t e = phys->read(phys->ctx, table, i);
        if ((e & VALID) != 0) {
            table = e & ADDR;
        } else {
            uint64_t t = 0;
            if (!qk_frames_take(frames, &t)) return QK_MMU_MEMORY;
            phys->zero(phys->ctx, t);
            phys->write(phys->ctx, table, i, t | VALID | TABLE);
            table = t;
        }
    }
    size_t i = tbl_index(va, 3);
    if ((phys->read(phys->ctx, table, i) & VALID) != 0) return QK_MMU_TAKEN;
    phys->write(phys->ctx, table, i, qk_mmu_entry(pa, a));
    return QK_MMU_OK;
}

static enum QkMmuErr copy_level(uint64_t from, unsigned level, const QkPhys *phys, QkFrames *frames, uint64_t *out) {
    uint64_t to = 0;
    if (!qk_frames_take(frames, &to)) return QK_MMU_MEMORY;
    phys->zero(phys->ctx, to);
    for (size_t i = 0; i < 512; ++i) {
        uint64_t e = phys->read(phys->ctx, from, i);
        if ((e & VALID) == 0) continue;
        uint64_t v = e;
        if (level < 2) {
            uint64_t sub = 0;
            enum QkMmuErr err = copy_level(e & ADDR, level + 1, phys, frames, &sub);
            if (err != QK_MMU_OK) return err;
            v = sub | (e & ~ADDR);
        }
        phys->write(phys->ctx, to, i, v);
    }
    *out = to;
    return QK_MMU_OK;
}

enum QkMmuErr qk_mmu_clone_root(uint64_t src, const QkPhys *phys, QkFrames *frames, uint64_t *out_root) {
    return copy_level(src, 0, phys, frames, out_root);
}

bool qk_mmu_walk(uint64_t root, uint64_t va, const QkPhys *phys, uint64_t *out_entry) {
    if ((va >> 48) != 0) return false;
    uint64_t table = root;
    for (unsigned level = 0; level < 3; ++level) {
        uint64_t e = phys->read(phys->ctx, table, tbl_index(va, level));
        if ((e & VALID) == 0) return false;
        table = e & ADDR;
    }
    uint64_t e = phys->read(phys->ctx, table, tbl_index(va, 3));
    if ((e & VALID) == 0) return false;
    if (out_entry) *out_entry = e;
    return true;
}

bool qk_mmu_user_readable(uint64_t root, uint64_t va, const QkPhys *phys, uint64_t *out_pa) {
    uint64_t e = 0;
    if (!qk_mmu_walk(root, va, phys, &e)) return false;
    if ((e & AP_EL0) == 0) return false;
    if (out_pa) *out_pa = (e & ADDR) | (va & (QK_PAGE - 1));
    return true;
}

bool qk_mmu_copy_from_user(uint64_t root, uint64_t va, uint8_t *out, size_t len, const QkPhys *phys) {
    size_t done = 0;
    while (done < len) {
        if (va > UINT64_MAX - (uint64_t)done) return false;
        uint64_t at = va + (uint64_t)done;
        uint64_t pa = 0;
        if (!qk_mmu_user_readable(root, at, phys, &pa)) return false;
        size_t n = (size_t)(QK_PAGE - (at % QK_PAGE));
        if (n > len - done) n = len - done;
        phys->get(phys->ctx, pa, out + done, n);
        done += n;
    }
    return true;
}
