// SPDX-License-Identifier: BSD-2-Clause
// AArch64 Stage 1 page tables (4 KiB pages, 48-bit VA, 4 levels).
#include "../qk-core/qk_core.h"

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
// Bits 55 to 58 of an entry are the kernel's own. This one marks a page that belongs to
// its address space alone, and is given back when the address space is destroyed.
static constexpr uint64_t OWNED = 1ULL << 55;
static constexpr uint64_t ADDR = 0x0000'ffff'ffff'f000ULL;

uint64_t qk_mmu_entry(uint64_t pa, enum QkAccess a) {
    uint64_t flags = 0;
    switch (a) {
    case QK_ACCESS_KERNEL_RX: flags = AP_RO | UXN; break;
    case QK_ACCESS_KERNEL_RO: flags = AP_RO | UXN | PXN; break;
    case QK_ACCESS_KERNEL_RW: flags = UXN | PXN; break;
    case QK_ACCESS_DEVICE: flags = ATTR_DEVICE | UXN | PXN; break;
    case QK_ACCESS_USER_RX: flags = AP_EL0 | AP_RO | PXN; break;
    case QK_ACCESS_USER_RO: flags = AP_EL0 | AP_RO | UXN | PXN; break;
    case QK_ACCESS_USER_RW: flags = AP_EL0 | UXN | PXN; break;
    case QK_ACCESS_USER_DEVICE: flags = ATTR_DEVICE | AP_EL0 | UXN | PXN; break;
    }
    bool device = (a == QK_ACCESS_DEVICE || a == QK_ACCESS_USER_DEVICE);
    return pa | flags | VALID | PAGE_BIT | AF | (device ? 0ULL : INNER);
}

static inline size_t tbl_index(uint64_t va, unsigned level) {
    return (size_t)((va >> (39u - 9u * level)) & 511u);
}

enum QkMmuErr qk_mmu_new_root(const QkPhys *phys, QkFrames *frames, uint64_t *out_root) {
    uint64_t t = 0;
    if (!qk_frames_take(frames, phys, &t)) return QK_MMU_MEMORY;
    phys->zero(phys->ctx, t);
    *out_root = t;
    return QK_MMU_OK;
}

static enum QkMmuErr map_page(uint64_t root, uint64_t va, uint64_t pa, enum QkAccess a, uint64_t extra,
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
            if (!qk_frames_take(frames, phys, &t)) return QK_MMU_MEMORY;
            phys->zero(phys->ctx, t);
            phys->write(phys->ctx, table, i, t | VALID | TABLE);
            table = t;
        }
    }
    size_t i = tbl_index(va, 3);
    if ((phys->read(phys->ctx, table, i) & VALID) != 0) return QK_MMU_TAKEN;
    phys->write(phys->ctx, table, i, qk_mmu_entry(pa, a) | extra);
    return QK_MMU_OK;
}

enum QkMmuErr qk_mmu_map(uint64_t root, uint64_t va, uint64_t pa, enum QkAccess a,
                         const QkPhys *phys, QkFrames *frames) {
    return map_page(root, va, pa, a, 0, phys, frames);
}

enum QkMmuErr qk_mmu_map_owned(uint64_t root, uint64_t va, uint64_t pa, enum QkAccess a,
                               const QkPhys *phys, QkFrames *frames) {
    return map_page(root, va, pa, a, OWNED, phys, frames);
}

bool qk_mmu_unmap(uint64_t root, uint64_t va, const QkPhys *phys, uint64_t *out_pa) {
    if ((va % QK_PAGE) != 0 || (va >> 48) != 0) return false;
    uint64_t table = root;
    for (unsigned level = 0; level < 3; ++level) {
        uint64_t e = phys->read(phys->ctx, table, tbl_index(va, level));
        if ((e & VALID) == 0) return false;
        table = e & ADDR;
    }
    size_t i = tbl_index(va, 3);
    uint64_t e = phys->read(phys->ctx, table, i);
    if ((e & VALID) == 0) return false;
    phys->write(phys->ctx, table, i, 0);
    if (out_pa) *out_pa = e & ADDR;
    return true;
}

static enum QkMmuErr copy_level(uint64_t from, unsigned level, const QkPhys *phys, QkFrames *frames, uint64_t *out) {
    uint64_t to = 0;
    if (!qk_frames_take(frames, phys, &to)) return QK_MMU_MEMORY;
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

void qk_mmu_destroy_user(uint64_t root, uint64_t floor, const QkPhys *phys, QkFrames *frames) {
    if (root == 0) return;
    for (size_t i0 = 0; i0 < 512; ++i0) {
        uint64_t e0 = phys->read(phys->ctx, root, i0);
        if ((e0 & VALID) == 0) continue;
        uint64_t l1 = e0 & ADDR;
        uint64_t va0 = (uint64_t)i0 << 39;
        for (size_t i1 = 0; i1 < 512; ++i1) {
            uint64_t e1 = phys->read(phys->ctx, l1, i1);
            if ((e1 & VALID) == 0) continue;
            uint64_t l2 = e1 & ADDR;
            uint64_t va1 = va0 | ((uint64_t)i1 << 30);
            for (size_t i2 = 0; i2 < 512; ++i2) {
                uint64_t e2 = phys->read(phys->ctx, l2, i2);
                if ((e2 & VALID) == 0) continue;
                uint64_t va2 = va1 | ((uint64_t)i2 << 21);
                if (va2 >= floor) continue; // Shared kernel L3 table.
                uint64_t l3 = e2 & ADDR;
                for (size_t i3 = 0; i3 < 512; ++i3) {
                    uint64_t e3 = phys->read(phys->ctx, l3, i3);
                    // A device window or a shared page is mapped here and owned elsewhere.
                    if ((e3 & VALID) != 0 && (e3 & OWNED) != 0) {
                        qk_frames_put(frames, phys, e3 & ADDR);
                    }
                }
                qk_frames_put(frames, phys, l3);
            }
            qk_frames_put(frames, phys, l2);
        }
        qk_frames_put(frames, phys, l1);
    }
    qk_frames_put(frames, phys, root);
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
