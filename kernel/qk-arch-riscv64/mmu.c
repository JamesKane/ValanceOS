// SPDX-License-Identifier: BSD-2-Clause
// RISC-V 64 Sv39 page tables (4 KiB pages, 39-bit low-half VA, 3 levels).
#include "../qk-core/qk_core.h"

static constexpr uint64_t PTE_V = 1ULL << 0;
static constexpr uint64_t PTE_R = 1ULL << 1;
static constexpr uint64_t PTE_W = 1ULL << 2;
static constexpr uint64_t PTE_X = 1ULL << 3;
static constexpr uint64_t PTE_U = 1ULL << 4;
static constexpr uint64_t PTE_A = 1ULL << 6;
static constexpr uint64_t PTE_D = 1ULL << 7;
// RSW bits 8..9 are reserved for supervisor software. Bit 8 marks a page owned
// exclusively by this address space, reclaimed by qk_mmu_destroy_user.
static constexpr uint64_t PTE_OWNED = 1ULL << 8;
static constexpr uint64_t PA_MASK = 0x00ff'ffff'ffff'f000ULL; // 56-bit Sv39 PA
static constexpr uint64_t VA_LIMIT = 1ULL << 38;              // Sv39 low-half (256 GiB)

static inline uint64_t pa_to_ppn(uint64_t pa) {
    return (pa >> 12) << 10;
}

static inline uint64_t pte_to_pa(uint64_t pte) {
    return ((pte >> 10) & 0x0fff'ffff'ffffULL) << 12;
}

static inline size_t tbl_index(uint64_t va, unsigned level) {
    // level 0 = VPN[2] (bits 38..30), level 1 = VPN[1] (bits 29..21), level 2 = VPN[0] (bits 20..12)
    return (size_t)((va >> (30u - 9u * level)) & 511u);
}

uint64_t qk_mmu_entry(uint64_t pa, enum QkAccess a) {
    uint64_t flags = 0;
    switch (a) {
    case QK_ACCESS_KERNEL_RX: flags = PTE_R | PTE_X | PTE_A; break;
    case QK_ACCESS_KERNEL_RO: flags = PTE_R | PTE_A; break;
    case QK_ACCESS_KERNEL_RW: flags = PTE_R | PTE_W | PTE_A | PTE_D; break;
    case QK_ACCESS_DEVICE: flags = PTE_R | PTE_W | PTE_A | PTE_D; break;
    case QK_ACCESS_USER_RX: flags = PTE_U | PTE_R | PTE_X | PTE_A; break;
    case QK_ACCESS_USER_RO: flags = PTE_U | PTE_R | PTE_A; break;
    case QK_ACCESS_USER_RW: flags = PTE_U | PTE_R | PTE_W | PTE_A | PTE_D; break;
    case QK_ACCESS_USER_DEVICE: flags = PTE_U | PTE_R | PTE_W | PTE_A | PTE_D; break;
    }
    return pa_to_ppn(pa) | flags | PTE_V;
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
    if (va >= VA_LIMIT || (pa & ~PA_MASK) != 0) return QK_MMU_OUT_OF_RANGE;
    uint64_t table = root;
    for (unsigned level = 0; level < 2; ++level) {
        size_t i = tbl_index(va, level);
        uint64_t e = phys->read(phys->ctx, table, i);
        if ((e & PTE_V) != 0) {
            table = pte_to_pa(e);
        } else {
            uint64_t t = 0;
            if (!qk_frames_take(frames, phys, &t)) return QK_MMU_MEMORY;
            phys->zero(phys->ctx, t);
            phys->write(phys->ctx, table, i, pa_to_ppn(t) | PTE_V);
            table = t;
        }
    }
    size_t i = tbl_index(va, 2);
    if ((phys->read(phys->ctx, table, i) & PTE_V) != 0) return QK_MMU_TAKEN;
    phys->write(phys->ctx, table, i, qk_mmu_entry(pa, a) | extra);
    return QK_MMU_OK;
}

enum QkMmuErr qk_mmu_map(uint64_t root, uint64_t va, uint64_t pa, enum QkAccess a,
                         const QkPhys *phys, QkFrames *frames) {
    return map_page(root, va, pa, a, 0, phys, frames);
}

enum QkMmuErr qk_mmu_map_owned(uint64_t root, uint64_t va, uint64_t pa, enum QkAccess a,
                               const QkPhys *phys, QkFrames *frames) {
    return map_page(root, va, pa, a, PTE_OWNED, phys, frames);
}

bool qk_mmu_unmap(uint64_t root, uint64_t va, const QkPhys *phys, uint64_t *out_pa) {
    if ((va % QK_PAGE) != 0 || va >= VA_LIMIT) return false;
    uint64_t table = root;
    for (unsigned level = 0; level < 2; ++level) {
        uint64_t e = phys->read(phys->ctx, table, tbl_index(va, level));
        if ((e & PTE_V) == 0) return false;
        table = pte_to_pa(e);
    }
    size_t i = tbl_index(va, 2);
    uint64_t e = phys->read(phys->ctx, table, i);
    if ((e & PTE_V) == 0) return false;
    phys->write(phys->ctx, table, i, 0);
    if (out_pa) *out_pa = pte_to_pa(e);
    return true;
}

static enum QkMmuErr copy_level(uint64_t from, unsigned level, const QkPhys *phys, QkFrames *frames, uint64_t *out) {
    uint64_t to = 0;
    if (!qk_frames_take(frames, phys, &to)) return QK_MMU_MEMORY;
    phys->zero(phys->ctx, to);
    for (size_t i = 0; i < 512; ++i) {
        uint64_t e = phys->read(phys->ctx, from, i);
        if ((e & PTE_V) == 0) continue;
        uint64_t v = e;
        if (level < 1) {
            uint64_t sub = 0;
            enum QkMmuErr err = copy_level(pte_to_pa(e), level + 1, phys, frames, &sub);
            if (err != QK_MMU_OK) return err;
            v = pa_to_ppn(sub) | (e & 0x3ffULL);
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
        if ((e0 & PTE_V) == 0) continue;
        uint64_t l1 = pte_to_pa(e0);
        uint64_t va0 = (uint64_t)i0 << 30;
        for (size_t i1 = 0; i1 < 512; ++i1) {
            uint64_t e1 = phys->read(phys->ctx, l1, i1);
            if ((e1 & PTE_V) == 0) continue;
            uint64_t va1 = va0 | ((uint64_t)i1 << 21);
            if (va1 >= floor) continue; // Shared kernel L0 (2 MiB) table.
            uint64_t l0 = pte_to_pa(e1);
            for (size_t i2 = 0; i2 < 512; ++i2) {
                uint64_t e2 = phys->read(phys->ctx, l0, i2);
                if ((e2 & PTE_V) != 0 && (e2 & PTE_OWNED) != 0) {
                    qk_frames_put(frames, phys, pte_to_pa(e2));
                }
            }
            qk_frames_put(frames, phys, l0);
        }
        qk_frames_put(frames, phys, l1);
    }
    qk_frames_put(frames, phys, root);
}

bool qk_mmu_walk(uint64_t root, uint64_t va, const QkPhys *phys, uint64_t *out_entry) {
    if (va >= VA_LIMIT) return false;
    uint64_t table = root;
    for (unsigned level = 0; level < 2; ++level) {
        uint64_t e = phys->read(phys->ctx, table, tbl_index(va, level));
        if ((e & PTE_V) == 0) return false;
        table = pte_to_pa(e);
    }
    uint64_t e = phys->read(phys->ctx, table, tbl_index(va, 2));
    if ((e & PTE_V) == 0) return false;
    if (out_entry) *out_entry = e;
    return true;
}

bool qk_mmu_user_readable(uint64_t root, uint64_t va, const QkPhys *phys, uint64_t *out_pa) {
    uint64_t e = 0;
    if (!qk_mmu_walk(root, va, phys, &e)) return false;
    if ((e & (PTE_U | PTE_R)) != (PTE_U | PTE_R)) return false;
    if (out_pa) *out_pa = pte_to_pa(e) | (va & (QK_PAGE - 1));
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
