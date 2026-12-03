// SPDX-License-Identifier: BSD-2-Clause
// qk-core: architecture-independent kernel logic. Freestanding C23.
#pragma once

#include "../../runtime/bootimage/bootimage.h"
#include <stddef.h>
#include <stdint.h>

static constexpr uint64_t QK_PAGE = 4096;

// ---- Physical memory interface ---------------------------------------------

typedef struct {
    void *ctx;
    uint64_t (*read)(void *ctx, uint64_t table, size_t idx);
    void (*write)(void *ctx, uint64_t table, size_t idx, uint64_t val);
    void (*zero)(void *ctx, uint64_t page);
    void (*put)(void *ctx, uint64_t at, const uint8_t *bytes, size_t len);
    void (*get)(void *ctx, uint64_t at, uint8_t *out, size_t len);
} QkPhys;

// ---- Frame allocator -------------------------------------------------------

static constexpr size_t QK_MAX_RUNS = 64;

typedef struct {
    uint64_t next;
    uint64_t end;
} QkRun;

typedef struct {
    QkRun runs[QK_MAX_RUNS];
    size_t n;
    uint64_t taken;
} QkFrames;

void qk_frames_init(QkFrames *f);
void qk_frames_add(QkFrames *f, uint64_t base, uint64_t len);
bool qk_frames_take(QkFrames *f, uint64_t *out_page);
uint64_t qk_frames_left(const QkFrames *f);

// ---- AArch64 Stage 1 MMU tables --------------------------------------------

enum QkAccess : uint8_t {
    QK_ACCESS_KERNEL_RX = 0,
    QK_ACCESS_KERNEL_RO,
    QK_ACCESS_KERNEL_RW,
    QK_ACCESS_DEVICE,
    QK_ACCESS_USER_RX,
    QK_ACCESS_USER_RO,
    QK_ACCESS_USER_RW,
};

enum QkMmuErr : uint8_t {
    QK_MMU_OK = 0,
    QK_MMU_MEMORY,
    QK_MMU_TAKEN,
    QK_MMU_UNALIGNED,
    QK_MMU_OUT_OF_RANGE,
};

uint64_t qk_mmu_entry(uint64_t pa, enum QkAccess a);
enum QkMmuErr qk_mmu_new_root(const QkPhys *phys, QkFrames *frames, uint64_t *out_root);
enum QkMmuErr qk_mmu_map(uint64_t root, uint64_t va, uint64_t pa, enum QkAccess a,
                         const QkPhys *phys, QkFrames *frames);
enum QkMmuErr qk_mmu_clone_root(uint64_t src, const QkPhys *phys, QkFrames *frames, uint64_t *out_root);
bool qk_mmu_walk(uint64_t root, uint64_t va, const QkPhys *phys, uint64_t *out_entry);
bool qk_mmu_user_readable(uint64_t root, uint64_t va, const QkPhys *phys, uint64_t *out_pa);
bool qk_mmu_copy_from_user(uint64_t root, uint64_t va, uint8_t *out, size_t len, const QkPhys *phys);

// ---- Program loader --------------------------------------------------------

typedef struct {
    uint64_t pc;
    uint64_t sp;
} QkStart;

enum QkLoadErr : uint8_t {
    QK_LOAD_OK = 0,
    QK_LOAD_MAP_MEMORY,
    QK_LOAD_MAP_TAKEN,
    QK_LOAD_MAP_UNALIGNED,
    QK_LOAD_MAP_OUT_OF_RANGE,
    QK_LOAD_OVER_KERNEL,
};

enum QkLoadErr qk_load(const BiImage *image, uint64_t root, uint64_t floor,
                       const QkPhys *phys, QkFrames *frames, QkStart *out_start);

// ---- Round-robin scheduler -------------------------------------------------

static constexpr uint64_t QK_SLICES_A_SECOND = 100;
static constexpr size_t QK_QUEUE_MAX = 64;

bool qk_sched_slice(uint64_t hz, uint64_t *out_ticks);

typedef struct {
    size_t ids[QK_QUEUE_MAX];
    size_t cap;
    size_t head;
    size_t len;
} QkQueue;

void qk_queue_init(QkQueue *q, size_t cap);
bool qk_queue_add(QkQueue *q, size_t id);
bool qk_queue_next(QkQueue *q, size_t *out_id);

// ---- Syscalls, traps, interrupts -------------------------------------------

static constexpr uint64_t QK_SYS_DEBUG = 26;
static constexpr uint64_t QK_SYS_EXIT = 27;
static constexpr uint64_t QK_SYS_STOP = 28;
static constexpr uint64_t QK_REFUSED = UINT64_MAX;
static constexpr uint64_t QK_DEBUG_MAX = 256;
static constexpr uint32_t QK_TIMER_LINE = 27;

enum QkCallKind : uint8_t {
    QK_CALL_DEBUG = 0,
    QK_CALL_EXIT,
    QK_CALL_STOP,
    QK_CALL_UNKNOWN,
};

typedef struct {
    enum QkCallKind kind;
    uint64_t a;
    uint64_t b;
} QkCall;

enum QkTrapKind : uint8_t {
    QK_TRAP_CALL = 0,
    QK_TRAP_INSTRUCTION,
    QK_TRAP_DATA,
    QK_TRAP_PC,
    QK_TRAP_SP,
    QK_TRAP_ILLEGAL,
    QK_TRAP_OTHER,
};

typedef struct {
    enum QkTrapKind kind;
    uint8_t ec;
} QkTrap;

enum QkIrqKind : uint8_t {
    QK_IRQ_TIMER = 0,
    QK_IRQ_SPURIOUS,
    QK_IRQ_OTHER,
};

typedef struct {
    enum QkIrqKind kind;
    uint32_t id;
} QkIrq;

QkCall qk_sys_decode(uint64_t number, uint64_t a, uint64_t b);
QkTrap qk_sys_classify(uint64_t esr);
QkIrq qk_sys_interrupt(uint32_t id);
