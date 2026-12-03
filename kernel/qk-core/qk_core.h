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

// ---- Frame allocator (bump runs + O(1) free list) --------------------------

static constexpr size_t QK_MAX_RUNS = 64;

typedef struct {
    uint64_t next;
    uint64_t end;
} QkRun;

typedef struct {
    QkRun runs[QK_MAX_RUNS];
    size_t n;
    uint64_t taken;
    uint64_t free_head;
    uint64_t free_count;
} QkFrames;

void qk_frames_init(QkFrames *f);
void qk_frames_add(QkFrames *f, uint64_t base, uint64_t len);
bool qk_frames_take(QkFrames *f, const QkPhys *phys, uint64_t *out_page);
void qk_frames_put(QkFrames *f, const QkPhys *phys, uint64_t page);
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
    QK_ACCESS_USER_DEVICE,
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
// The same, for a page that belongs to this address space alone: qk_mmu_destroy_user
// gives back owned pages, and only those. A device window or shared page is not owned.
enum QkMmuErr qk_mmu_map_owned(uint64_t root, uint64_t va, uint64_t pa, enum QkAccess a,
                               const QkPhys *phys, QkFrames *frames);
bool qk_mmu_unmap(uint64_t root, uint64_t va, const QkPhys *phys, uint64_t *out_pa);
enum QkMmuErr qk_mmu_clone_root(uint64_t src, const QkPhys *phys, QkFrames *frames, uint64_t *out_root);
void qk_mmu_destroy_user(uint64_t root, uint64_t floor, const QkPhys *phys, QkFrames *frames);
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

// ---- Generational handles & capability slots -------------------------------

// A slot and the generation of what lives there. A generation only goes up, and a
// slot whose generation has run out is retired, so an old handle never comes true again.
typedef struct {
    uint16_t index;
    uint32_t gen;
} QkHandle;

static constexpr uint32_t QK_GEN_LAST = UINT32_MAX;

static constexpr QkHandle QK_NIL = { UINT16_MAX, 0 };

static inline bool qk_handle_eq(QkHandle a, QkHandle b) {
    return a.index == b.index && a.gen == b.gen;
}

enum QkCapKind : uint8_t {
    QK_CAP_NONE = 0,
    QK_CAP_OWN,
    QK_CAP_CHILD,
    QK_CAP_ENDPOINT_CLIENT,
    QK_CAP_ENDPOINT_SERVER,
    QK_CAP_SIGNAL,
    QK_CAP_RAISER,
    QK_CAP_WAITSET,
    QK_CAP_LEASE,
    QK_CAP_WINDOW,
    QK_CAP_STREAM,
    QK_CAP_MEMORY,
};

static constexpr uint16_t QK_CAP_FLAG_SPAWN = 1u << 0;

// With a server capability as the source of a watch, this bit in the source slot asks
// for calls arriving. Without it the watch is for the last sender going.
static constexpr uint32_t QK_WATCH_CALLS = 1u << 31;

typedef struct {
    enum QkCapKind kind;
    bool in_flight;
    uint16_t flags;
    QkHandle target;
    uint64_t badge;
} QkCap;

// ---- Domains, budgets, and bounded teardown --------------------------------

static constexpr size_t QK_MAX_DOMAINS = 64;
static constexpr size_t QK_MAX_SLOTS = 64;
static constexpr size_t QK_MAX_PINS = 16;
static constexpr uint16_t QK_ROOT_DOMAIN = 0;

enum QkLife : uint8_t {
    QK_LIFE_FREE = 0,
    QK_LIFE_ALIVE,
    QK_LIFE_DYING,
};

enum QkDomErr : uint8_t {
    QK_DOM_OK = 0,
    QK_DOM_BUDGET,
    QK_DOM_DEAD,
    QK_DOM_STALE,
    QK_DOM_NOT_PARENT,
    QK_DOM_EXHAUSTED,
    QK_DOM_NOTHING,
};

#ifdef QK_CHECK_FLAWS
enum QkDomFlaw : uint8_t {
    QK_DFLAW_NONE = 0,
    QK_DFLAW_FREE_CHILD,
    QK_DFLAW_KILL_SKIPS_CHILDREN,
    QK_DFLAW_REFUND_PIN_AT_DEATH,
    QK_DFLAW_CHARGE_DIES_WITH_DOMAIN,
    QK_DFLAW_CREATE_WHILE_DYING,
    QK_DFLAW_NO_GENERATION,
    QK_DFLAW_UNPIN_KEEPS_CHARGE,
    QK_DFLAW_ANYONE_KILLS,
    QK_DFLAW_GENERATION_WRAPS,
};
#endif

typedef struct {
    enum QkLife life;
    uint16_t parent;
    uint32_t generation;
    uint32_t budget;
    uint32_t objects;
    uint8_t reserved_slots;
    QkCap caps[QK_MAX_SLOTS];
} QkDomain;

typedef struct {
    bool active;
    uint16_t owner;
} QkPin;

typedef struct {
    QkDomain domains[QK_MAX_DOMAINS];
    size_t cap_domains;
    QkPin pins[QK_MAX_PINS];
    size_t cap_pins;
#ifdef QK_CHECK_FLAWS
    enum QkDomFlaw flaw;
#endif
} QkDomainTable;

void qk_domains_init(QkDomainTable *t, size_t max_domains, size_t max_pins, uint32_t root_budget);
enum QkDomErr qk_domains_create(QkDomainTable *t, uint16_t parent, uint32_t grant, QkHandle *out_cap);
enum QkDomErr qk_domains_alloc(QkDomainTable *t, uint16_t d);
enum QkDomErr qk_domains_free(QkDomainTable *t, uint16_t d);
enum QkDomErr qk_domains_pin(QkDomainTable *t, uint16_t d, size_t pin);
enum QkDomErr qk_domains_unpin(QkDomainTable *t, size_t pin);
enum QkDomErr qk_domains_kill(QkDomainTable *t, QkHandle cap, uint16_t by);
bool qk_domains_advance(QkDomainTable *t, uint16_t *out_finished);

bool qk_domain_grant(QkDomainTable *t, uint16_t d, uint32_t slot, QkCap cap);
bool qk_domain_alloc_slot(const QkDomainTable *t, uint16_t d, uint32_t *out_slot);
enum QkDomErr qk_domain_close_cap(QkDomainTable *t, uint16_t d, uint32_t slot, QkCap *out_old);

// ---- Compact syscall ABI (0..N), traps, interrupts -------------------------

static constexpr uint64_t QK_SYS_EXIT = 0;
static constexpr uint64_t QK_SYS_DEBUG = 1;
static constexpr uint64_t QK_SYS_KILL = 2;
static constexpr uint64_t QK_SYS_CLOSE = 3;
static constexpr uint64_t QK_SYS_CALL = 4;
static constexpr uint64_t QK_SYS_TRY_RECV = 5;
static constexpr uint64_t QK_SYS_REPLY = 6;
static constexpr uint64_t QK_SYS_SIGNAL_RAISE = 7;
static constexpr uint64_t QK_SYS_WS_WATCH = 8;
static constexpr uint64_t QK_SYS_WS_UNWATCH = 9;
static constexpr uint64_t QK_SYS_WS_WAIT = 10;
static constexpr uint64_t QK_SYS_LEASE_END = 11;
static constexpr uint64_t QK_SYS_LEASE_RELEASE = 12;
static constexpr uint64_t QK_SYS_LEASE_DONE = 13;

static constexpr uint64_t QK_REFUSED = UINT64_MAX;
static constexpr uint64_t QK_DEBUG_MAX = 256;
static constexpr uint32_t QK_TIMER_LINE = 27;

enum QkCallKind : uint8_t {
    QK_CALL_EXIT = 0,
    QK_CALL_DEBUG,
    QK_CALL_KILL,
    QK_CALL_CLOSE,
    QK_CALL_CALL,
    QK_CALL_TRY_RECV,
    QK_CALL_REPLY,
    QK_CALL_SIGNAL_RAISE,
    QK_CALL_WS_WATCH,
    QK_CALL_WS_UNWATCH,
    QK_CALL_WS_WAIT,
    QK_CALL_LEASE_END,
    QK_CALL_LEASE_RELEASE,
    QK_CALL_LEASE_DONE,
    QK_CALL_UNKNOWN,
};

typedef struct {
    enum QkCallKind kind;
    uint64_t a;
    uint64_t b;
    uint64_t c;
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

QkCall qk_sys_decode(uint64_t number, uint64_t a, uint64_t b, uint64_t c);
QkTrap qk_sys_classify(uint64_t esr);
QkIrq qk_sys_interrupt(uint32_t id);
