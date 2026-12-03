// SPDX-License-Identifier: BSD-2-Clause
// Architecture-independent kernel runtime: boot validation, manifest grants,
// domain/IPC/lease wiring, syscall dispatch, scheduler loop, and reporting.
// Zero inline assembly and zero ISA conditionals. Freestanding C23.
#include "../../runtime/bootimage/bootimage.h"
#include "../../runtime/handoff/handoff.h"
#include "../../runtime/manifest/manifest.h"
#include "qk_arch.h"
#include "qk_core.h"
#include "qk_ipc.h"
#include "qk_lease.h"

extern const Manifest MANIFEST;

static constexpr uint64_t SPAN = 2ULL << 20;

// Compiler-generated freestanding helpers.
void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
void *memmove(void *dst, const void *src, size_t n);

void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = dst;
    const uint8_t *s = src;
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
    return dst;
}

void *memset(void *dst, int c, size_t n) {
    uint8_t *d = dst;
    for (size_t i = 0; i < n; ++i) d[i] = (uint8_t)c;
    return dst;
}

void *memmove(void *dst, const void *src, size_t n) {
    uint8_t *d = dst;
    const uint8_t *s = src;
    if (d < s) {
        for (size_t i = 0; i < n; ++i) d[i] = s[i];
    } else {
        for (size_t i = n; i > 0; --i) d[i - 1] = s[i - 1];
    }
    return dst;
}

enum EndKind : uint8_t {
    END_EXIT = 0,
    END_KILLED,
    END_KILLED_BY_PARENT,
    END_PREEMPTED,
    END_BLOCKED,
};

typedef struct {
    enum EndKind kind;
    const char *why;
    uint64_t val;
} End;

typedef struct {
    QkUserCtx ctx;
    uint64_t root;
    const char *name;
    uint64_t slices;
    uint64_t used;
    bool reported;
} RtDomain;

static QkDomainTable g_doms;
static QkIpc g_ipc;
static QkLeaseGraph g_leases;
static QkQueue g_queue;
static RtDomain g_rt[QK_MAX_DOMAINS];

typedef struct {
    uint16_t dom;
    uint64_t va;
    uint64_t pa;
} WinMap;
static WinMap g_win_maps[QK_MAX_WINDOWS];
static uint64_t g_mem_pa[QK_MAX_MEMS];
static uint16_t g_cur_dom;
static End g_outcome;
static uint32_t g_level;
static QkFrames g_frames;
static uint64_t g_kernel_root;
static uint64_t g_floor;
static uint64_t g_reclaimed_pages;

void qk_rt_put(const char *s) {
    while (*s) qk_arch_putc((uint8_t)*s++);
}

static void hex(uint64_t v) {
    static const char HEX[] = "0123456789abcdef";
    qk_rt_put("0x");
    bool on = false;
    for (int i = 15; i >= 0; --i) {
        uint64_t d = (v >> (i * 4)) & 0xfu;
        if (d != 0 || on || i == 0) {
            on = true;
            qk_arch_putc((uint8_t)HEX[d]);
        }
    }
}

void qk_rt_field(const char *name, uint64_t v) {
    qk_rt_put(" ");
    qk_rt_put(name);
    qk_rt_put("=");
    hex(v);
}

uint32_t qk_rt_level(void) {
    return g_level;
}

[[noreturn]] void qk_rt_die(const char *why) {
    qk_rt_put("\r\nQK-PANIC ");
    qk_rt_put(why);
    qk_rt_put("\r\n");
    qk_arch_power_off(g_level, true);
}

static uint64_t ram_read(void *ctx, uint64_t t, size_t i) {
    (void)ctx;
    return *((volatile const uint64_t *)(uintptr_t)t + i);
}
static void ram_write(void *ctx, uint64_t t, size_t i, uint64_t v) {
    (void)ctx;
    *((volatile uint64_t *)(uintptr_t)t + i) = v;
}
static void ram_zero(void *ctx, uint64_t page) {
    (void)ctx;
    memset((void *)(uintptr_t)page, 0, (size_t)QK_PAGE);
}
static void ram_put(void *ctx, uint64_t at, const uint8_t *bytes, size_t len) {
    (void)ctx;
    memcpy((void *)(uintptr_t)at, bytes, len);
}
static void ram_get(void *ctx, uint64_t at, uint8_t *out, size_t len) {
    (void)ctx;
    memcpy(out, (const void *)(uintptr_t)at, len);
}

static const QkPhys RAM = {
    .ctx = nullptr,
    .read = ram_read,
    .write = ram_write,
    .zero = ram_zero,
    .put = ram_put,
    .get = ram_get,
};

static void hal_win_map(void *ctx, uint8_t w) {
    (void)ctx;
    WinMap *m = &g_win_maps[w];
    if (m->va != 0 && m->dom < g_doms.cap_domains && g_rt[m->dom].root != 0) {
        (void)qk_mmu_map(g_rt[m->dom].root, m->va, m->pa, QK_ACCESS_USER_DEVICE, &RAM, &g_frames);
    }
}
static void hal_win_unmap(void *ctx, uint8_t w) {
    (void)ctx;
    WinMap *m = &g_win_maps[w];
    if (m->va != 0 && m->dom < g_doms.cap_domains && g_rt[m->dom].root != 0) {
        (void)qk_mmu_unmap(g_rt[m->dom].root, m->va, &RAM, nullptr);
        qk_arch_flush_tlb();
    }
}
static bool hal_always_true(void *ctx, uint8_t idx) {
    (void)ctx;
    (void)idx;
    return true;
}
static void hal_free_mem(void *ctx, uint8_t m) {
    (void)ctx;
    if (g_mem_pa[m] != 0) {
        qk_frames_put(&g_frames, &RAM, g_mem_pa[m]);
        g_mem_pa[m] = 0;
    }
}

static const QkLeaseHal LEASE_HAL = {
    .ctx = nullptr,
    .map = hal_win_map,
    .unmap = hal_win_unmap,
    .tlb_clean = hal_always_true,
    .stream_drained = hal_always_true,
    .peer_stopped = hal_always_true,
    .free_mem = hal_free_mem,
};

static void report_domain(uint16_t d, End end) {
    RtDomain *s = &g_rt[d];
    if (s->reported) return;
    s->reported = true;
    qk_rt_put("QK-DOMAIN ");
    qk_rt_put(s->name ? s->name : "?");
    switch (end.kind) {
    case END_EXIT:
        qk_rt_field("exit", end.val);
        break;
    case END_KILLED:
        qk_rt_put(" killed=");
        qk_rt_put(end.why);
        qk_rt_field("at", end.val);
        break;
    case END_KILLED_BY_PARENT:
        qk_rt_put(" killed=parent");
        break;
    case END_PREEMPTED:
    case END_BLOCKED:
        qk_rt_put(" running");
        break;
    }
    qk_rt_field("slices", s->slices);
    qk_rt_field("used", s->used);
    qk_rt_put("\r\n");
}

static void reclaim_domain_space(uint16_t d) {
    if (g_rt[d].root != 0) {
        uint64_t before = qk_frames_left(&g_frames);
        qk_mmu_destroy_user(g_rt[d].root, g_floor, &RAM, &g_frames);
        g_rt[d].root = 0;
        g_reclaimed_pages += qk_frames_left(&g_frames) - before;
    }
}

static void wake_ready_ipc_domains(void) {
    for (uint16_t d = 0; d < g_doms.cap_domains; ++d) {
        if (g_doms.domains[d].life != QK_LIFE_ALIVE) continue;
        if (g_ipc.thr[d] == QK_THR_ANSWERED_OK || g_ipc.thr[d] == QK_THR_ANSWERED_GONE) {
            bool ok = false;
            uint64_t val = 0;
            uint32_t gslot = QK_NO_GIFT;
            if (qk_ipc_call_returned(&g_ipc, d, &ok, &val, &gslot) == QK_IPC_OK) {
                qk_arch_ctx_set_ret2(&g_rt[d].ctx, ok ? val : QK_REFUSED, (uint64_t)gslot);
                (void)qk_queue_add(&g_queue, d);
            }
        } else if (g_ipc.thr[d] == QK_THR_WOKEN) {
            bool got = false;
            uint64_t key = 0;
            if (qk_ipc_wait_resume(&g_ipc, d, &got, &key) == QK_IPC_OK) {
                qk_arch_ctx_set_ret1(&g_rt[d].ctx, got ? key : QK_REFUSED);
                (void)qk_queue_add(&g_queue, d);
            }
        }
    }
}

static void drain_dying_domains(void) {
    uint16_t fin = UINT16_MAX;
    // qk_ipc_reap closes a dying domain's capabilities before its table is wiped.
    while (qk_ipc_reap(&g_ipc, &fin)) {
        if (fin != UINT16_MAX) {
            qk_lease_domain_died(&g_leases, fin);
            while (qk_lease_advance(&g_leases, &LEASE_HAL)) {}
            if (!g_rt[fin].reported) {
                report_domain(fin, (End){ END_KILLED_BY_PARENT, nullptr, 0 });
            }
            reclaim_domain_space(fin);
        }
    }
    wake_ready_ipc_domains();
}

void qk_rt_on_fault(const char *why, uint64_t addr) {
    g_outcome = (End){ END_KILLED, why, addr };
}

void qk_rt_on_timer(void) {
    g_outcome = (End){ END_PREEMPTED, nullptr, 0 };
}

bool qk_rt_on_syscall(uint64_t num, uint64_t a, uint64_t b, uint64_t c,
                      uint64_t *r0, uint64_t *r1, uint64_t *r2) {
    QkCall call = qk_sys_decode(num, a, b, c);
    uint64_t result = QK_REFUSED;
    switch (call.kind) {
    case QK_CALL_EXIT:
        g_outcome = (End){ END_EXIT, nullptr, call.a };
        return false;
    case QK_CALL_DEBUG:
        if (call.b > QK_DEBUG_MAX) {
            result = QK_REFUSED;
        } else {
            uint8_t buf[QK_DEBUG_MAX];
            size_t len = (size_t)call.b;
            if (qk_mmu_copy_from_user(g_rt[g_cur_dom].root, call.a, buf, len, &RAM)) {
                qk_rt_put("[");
                qk_rt_put(g_rt[g_cur_dom].name);
                qk_rt_put("] ");
                for (size_t i = 0; i < len; ++i) {
                    uint8_t ch = (buf[i] >= 0x20u && buf[i] <= 0x7eu) ? buf[i] : (uint8_t)'?';
                    qk_arch_putc(ch);
                }
                qk_rt_put("\r\n");
                result = 0;
            } else {
                result = QK_REFUSED;
            }
        }
        break;
    case QK_CALL_KILL:
        if (call.a < QK_MAX_SLOTS) {
            QkCap cap = g_doms.domains[g_cur_dom].caps[(size_t)call.a];
            if (cap.kind == QK_CAP_CHILD &&
                qk_domains_kill(&g_doms, cap.target, g_cur_dom) == QK_DOM_OK) {
                drain_dying_domains();
                result = 0;
            }
        }
        break;
    case QK_CALL_CLOSE:
        if (call.a < QK_MAX_SLOTS &&
            qk_ipc_close_cap(&g_ipc, g_cur_dom, (uint32_t)call.a) == QK_IPC_OK) {
            wake_ready_ipc_domains();
            result = 0;
        }
        break;
    case QK_CALL_CALL: {
        enum QkIpcErr e = qk_ipc_call(&g_ipc, g_cur_dom, (uint32_t)call.a, call.b, (uint32_t)call.c);
        if (e == QK_IPC_OK) {
            wake_ready_ipc_domains();
            g_outcome = (End){ END_BLOCKED, nullptr, 0 };
            return false;
        }
        result = QK_REFUSED;
        break;
    }
    case QK_CALL_TRY_RECV: {
        uint16_t from = 0;
        uint64_t arg = 0;
        uint32_t gslot = QK_NO_GIFT;
        if (qk_ipc_try_recv(&g_ipc, g_cur_dom, (uint32_t)call.a, &from, &arg, &gslot) == QK_IPC_OK) {
            *r1 = arg;
            *r2 = (uint64_t)gslot;
            result = (uint64_t)from;
        } else {
            result = QK_REFUSED;
        }
        break;
    }
    case QK_CALL_REPLY:
        if (qk_ipc_reply(&g_ipc, g_cur_dom, (uint32_t)call.a, call.b, (uint32_t)call.c) == QK_IPC_OK) {
            wake_ready_ipc_domains();
            result = 0;
        } else {
            result = QK_REFUSED;
        }
        break;
    case QK_CALL_SIGNAL_RAISE:
        if (qk_ipc_raise(&g_ipc, g_cur_dom, (uint32_t)call.a) == QK_IPC_OK) {
            wake_ready_ipc_domains();
            result = 0;
        }
        break;
    case QK_CALL_WS_WATCH:
        if (qk_ipc_watch(&g_ipc, g_cur_dom, (uint32_t)call.a, (uint32_t)call.b & ~QK_WATCH_CALLS, call.c,
                         ((uint32_t)call.b & QK_WATCH_CALLS) != 0) == QK_IPC_OK) {
            result = 0;
        }
        break;
    case QK_CALL_WS_UNWATCH:
        if (qk_ipc_unwatch(&g_ipc, g_cur_dom, (uint32_t)call.a, call.b) == QK_IPC_OK) {
            result = 0;
        }
        break;
    case QK_CALL_WS_WAIT: {
        bool got = false;
        uint64_t key = 0;
        if (qk_ipc_wait(&g_ipc, g_cur_dom, (uint32_t)call.a, call.b, &got, &key) == QK_IPC_OK) {
            if (got) {
                result = key;
            } else {
                g_outcome = (End){ END_BLOCKED, nullptr, 0 };
                return false;
            }
        }
        break;
    }
    case QK_CALL_LEASE_END:
        if (call.a < QK_MAX_SLOTS) {
            QkCap cap = g_doms.domains[g_cur_dom].caps[(size_t)call.a];
            if (cap.kind == QK_CAP_LEASE &&
                qk_lease_end(&g_leases, (uint8_t)cap.target.index, g_cur_dom) == QK_LE_OK) {
                while (qk_lease_advance(&g_leases, &LEASE_HAL)) {}
                result = 0;
            }
        }
        break;
    case QK_CALL_LEASE_RELEASE:
        if (call.a < QK_MAX_SLOTS) {
            QkCap cap = g_doms.domains[g_cur_dom].caps[(size_t)call.a];
            if (cap.kind == QK_CAP_LEASE &&
                qk_lease_release(&g_leases, (uint8_t)cap.target.index, g_cur_dom) == QK_LE_OK) {
                while (qk_lease_advance(&g_leases, &LEASE_HAL)) {}
                result = 0;
            }
        }
        break;
    case QK_CALL_LEASE_DONE:
        if (call.a < QK_MAX_SLOTS) {
            QkCap cap = g_doms.domains[g_cur_dom].caps[(size_t)call.a];
            if (cap.kind == QK_CAP_LEASE &&
                qk_lease_provider_done(&g_leases, (uint8_t)cap.target.index, g_cur_dom, call.b != 0, &LEASE_HAL) == QK_LE_OK) {
                while (qk_lease_advance(&g_leases, &LEASE_HAL)) {}
                result = 0;
            }
        }
        break;
    case QK_CALL_UNKNOWN:
        result = QK_REFUSED;
        break;
    }
    *r0 = result;
    return true;
}

static void map_range(uint64_t root, uint64_t base, uint64_t len, enum QkAccess a, QkFrames *frames) {
    for (uint64_t p = base; p < base + len; p += QK_PAGE) {
        if (qk_mmu_map(root, p, p, a, &RAM, frames) != QK_MMU_OK) qk_rt_die("can't build the kernel's map");
    }
}

static bool expire_waits(uint64_t now) {
    bool sleepers = false;
    for (size_t i = 0; i < g_doms.cap_domains; ++i) {
        uint16_t d = (uint16_t)i;
        if (g_doms.domains[d].life != QK_LIFE_ALIVE || g_ipc.thr[d] != QK_THR_PARKED) continue;
        if (g_ipc.thr_deadline[d] == 0) continue;
        if (now >= g_ipc.thr_deadline[d] && qk_ipc_wait_timeout(&g_ipc, d) == QK_IPC_OK) {
            qk_arch_ctx_set_ret1(&g_rt[d].ctx, QK_REFUSED);
            (void)qk_queue_add(&g_queue, d);
        } else {
            sleepers = true;
        }
    }
    return sleepers;
}

[[noreturn]] void qk_rt_kmain(const uint8_t *at) {
    size_t n = 0;
    if (ho_length_of(at, 16, &n) != HO_OK) qk_rt_die("no handoff");
    HoHandoff h = {};
    if (ho_parse(at, n, &h) != HO_OK) qk_rt_die("the handoff doesn't parse");
    g_level = h.level;

    const uint8_t *image = (const uint8_t *)(uintptr_t)h.bundle;
    BiBundle bundle = {};
    if (bi_bundle_parse(image, (size_t)h.bundle_len, &bundle) != BI_OK) qk_rt_die("the bundle didn't survive");
    if (bi_bundle_for_chip_cstr(&bundle, MANIFEST.chip) != BI_OK) qk_rt_die("a bundle for another chip");
    if (manifest_validate(&MANIFEST).kind != MAN_OK) qk_rt_die("the manifest doesn't check out");
    for (size_t i = 0; i < MANIFEST.domains_len; ++i) {
        if (MANIFEST.domains[i].image != nullptr && !bi_bundle_find_cstr(&bundle, MANIFEST.domains[i].image, nullptr)) {
            qk_rt_die("the bundle lacks an image");
        }
    }
    BiImage kernel = {};
    if (!bi_bundle_find_cstr(&bundle, "kernel", &kernel)) qk_rt_die("no kernel in the bundle");

    qk_frames_init(&g_frames);
    for (size_t i = 0; i < h.count; ++i) {
        HoRegion r = ho_region_at(&h, i);
        if (r.kind == HO_KIND_FREE) qk_frames_add(&g_frames, r.base, r.len);
    }
    if (qk_mmu_new_root(&RAM, &g_frames, &g_kernel_root) != QK_MMU_OK) qk_rt_die("no memory");
    for (size_t i = 0; i < kernel.count; ++i) {
        BiSegment s = bi_image_segment(&kernel, i);
        enum QkAccess a = (s.flags & BI_EXEC)    ? QK_ACCESS_KERNEL_RX
                          : (s.flags & BI_WRITE) ? QK_ACCESS_KERNEL_RW
                                                 : QK_ACCESS_KERNEL_RO;
        uint64_t len = (s.mem_len + QK_PAGE - 1) & ~(QK_PAGE - 1);
        map_range(g_kernel_root, s.va, len, a, &g_frames);
    }
    for (size_t i = 0; i < h.count; ++i) {
        HoRegion r = ho_region_at(&h, i);
        enum QkAccess a = QK_ACCESS_KERNEL_RO;
        switch (r.kind) {
        case HO_KIND_FREE:
        case HO_KIND_STACK: a = QK_ACCESS_KERNEL_RW; break;
        case HO_KIND_BUNDLE:
        case HO_KIND_HANDOFF:
        case HO_KIND_TABLES: a = QK_ACCESS_KERNEL_RO; break;
        case HO_KIND_KERNEL:
        case HO_KIND_RESERVED:
        case HO_KIND_RUNTIME:
        case HO_KIND_UNUSABLE: continue;
        }
        map_range(g_kernel_root, r.base, r.len, a, &g_frames);
    }
    uint64_t low = qk_arch_map_devices(g_kernel_root, &RAM, &g_frames);
    qk_arch_enable_mmu(g_kernel_root);

    uint64_t hz = qk_arch_counter_hz();
    uint64_t slice = 0;
    if (!qk_sched_slice(hz, &slice)) qk_rt_die("no counter frequency");
    qk_rt_put("\r\nQK-BOOT");
    qk_rt_field("el", (uint64_t)h.level);
    qk_rt_field("domains", (uint64_t)MANIFEST.domains_len);
    qk_rt_field("free", qk_frames_left(&g_frames));
    qk_rt_field("hz", hz);
    qk_rt_field("slice", slice);
    qk_rt_put("\r\n");
    qk_arch_init_irq();

    g_floor = low & ~(SPAN - 1);
    for (size_t i = 0; i < h.count; ++i) {
        HoRegion r = ho_region_at(&h, i);
        if (r.kind != HO_KIND_RESERVED && r.kind != HO_KIND_RUNTIME && r.kind != HO_KIND_UNUSABLE && r.base < g_floor) {
            qk_rt_die("kernel memory below the domains' floor");
        }
    }

    if (MANIFEST.domains_len > QK_MAX_DOMAINS) qk_rt_die("more domains than slots");
    qk_domains_init(&g_doms, QK_MAX_DOMAINS, QK_MAX_PINS, (uint32_t)manifest_total_budget(&MANIFEST));
    qk_ipc_init(&g_ipc, &g_doms, QK_MAX_OBJECTS, QK_MAX_SLOTS);
    qk_lease_init(&g_leases);
    qk_queue_init(&g_queue, QK_MAX_DOMAINS);

    if (MANIFEST.supplies_len > QK_MAX_LEASES) qk_rt_die("more supplies than leases");
    for (size_t s = 0; s < MANIFEST.supplies_len; ++s) {
        const ManSupply *sup = &MANIFEST.supplies[s];
        uint8_t pars[QK_LEASE_PARENTS] = { QK_NO_LEASE, QK_NO_LEASE, QK_NO_LEASE, QK_NO_LEASE };
        for (size_t p = 0; p < sup->under_len && p < QK_LEASE_PARENTS; ++p) pars[p] = (uint8_t)sup->under[p];
        uint16_t prov = (sup->by == MAN_NONE) ? QK_DOM_NONE : sup->by;
        if (qk_lease_mint(&g_leases, (uint8_t)s, prov, QK_DOM_KERNEL, pars) != QK_LE_OK) {
            qk_rt_die("a supply lease won't mint");
        }
    }

    for (size_t i = 0; i < MANIFEST.domains_len; ++i) {
        const ManDomain *d = &MANIFEST.domains[i];
        uint16_t slot_id = QK_ROOT_DOMAIN;
        if (i > 0) {
            QkHandle hcap = {};
            if (qk_domains_create(&g_doms, d->parent, d->budget, &hcap) != QK_DOM_OK || hcap.index != i) {
                qk_rt_die("domain create failed");
            }
            slot_id = hcap.index;
        }
        g_rt[slot_id].name = d->name;
        if (!d->image) continue;
        BiImage prog = {};
        if (!bi_bundle_find_cstr(&bundle, d->image, &prog)) qk_rt_die("an image went missing");
        uint64_t user = 0;
        if (qk_mmu_clone_root(g_kernel_root, &RAM, &g_frames, &user) != QK_MMU_OK) qk_rt_die("no memory for a domain");
        QkStart st = {};
        if (qk_load(&prog, user, g_floor, &RAM, &g_frames, &st) != QK_LOAD_OK) qk_rt_die("a program won't load");
        RtDomain *s = &g_rt[slot_id];
        memset(s, 0, sizeof(*s));
        s->root = user;
        s->name = d->name;
        qk_arch_ctx_init(&s->ctx, st.pc, st.sp);
        if (!qk_queue_add(&g_queue, slot_id)) qk_rt_die("the run queue refused a domain");
    }

    QkHandle ep_handles[QK_MAX_OBJECTS];
    for (size_t e = 0; e < MANIFEST.endpoints_len; ++e) {
        if (!qk_ipc_new_endpoint(&g_ipc, &ep_handles[e])) qk_rt_die("endpoint alloc failed");
    }

    for (size_t i = 0; i < MANIFEST.grants_len; ++i) {
        const ManGrant *g = &MANIFEST.grants[i];
        bool ok_grant = true;
        QkCap cap = {};
        switch (g->what.kind) {
        case MAN_WHAT_OWN:
            cap = (QkCap){
                .kind = QK_CAP_OWN,
                .flags = g->what.own.spawn ? QK_CAP_FLAG_SPAWN : 0,
                .target = { g->domain, g_doms.domains[g->domain].generation },
            };
            ok_grant = qk_domain_grant(&g_doms, g->domain, g->slot, cap);
            break;
        case MAN_WHAT_CHILD:
            cap = (QkCap){
                .kind = QK_CAP_CHILD,
                .target = { g->what.child, g_doms.domains[g->what.child].generation },
            };
            ok_grant = qk_domain_grant(&g_doms, g->domain, g->slot, cap);
            break;
        case MAN_WHAT_SERVER:
            ok_grant = qk_ipc_grant_server(&g_ipc, g->domain, g->slot, ep_handles[g->what.server]);
            break;
        case MAN_WHAT_CLIENT:
            ok_grant = qk_ipc_grant_client(&g_ipc, g->domain, g->slot, ep_handles[g->what.client], (uint64_t)g->domain);
            break;
        case MAN_WHAT_PORT:
        case MAN_WHAT_MEMORY:
        case MAN_WHAT_BUFFER:
        case MAN_WHAT_RING:
        case MAN_WHAT_TRAP:
        case MAN_WHAT_WINDOW:
        case MAN_WHAT_RECEIVED:
            continue;
        }
        if (!ok_grant) qk_rt_die("manifest grant failed");
    }

    while (true) {
        bool sleepers = expire_waits(qk_arch_now_ticks());
        size_t idx = 0;
        if (!qk_queue_next(&g_queue, &idx)) {
            if (!sleepers) break;
            qk_arch_idle_hint();
            continue;
        }
        uint16_t d = (uint16_t)idx;
        if (g_doms.domains[d].life != QK_LIFE_ALIVE) continue;
        RtDomain *s = &g_rt[d];
        g_cur_dom = d;
        qk_arch_switch_root(s->root);
        uint64_t began = qk_arch_now_ticks();
        qk_arch_arm_timer(began + slice);
        qk_arch_run_user(&s->ctx);
        s->used += qk_arch_now_ticks() - began;
        ++s->slices;
        if (g_outcome.kind == END_PREEMPTED) {
            if (g_doms.domains[d].life == QK_LIFE_ALIVE) {
                if (!qk_queue_add(&g_queue, d)) qk_rt_die("a domain was queued twice");
            }
        } else if (g_outcome.kind == END_BLOCKED) {
            // Parked in call/wait until woken.
        } else {
            report_domain(d, g_outcome);
            qk_arch_switch_root(g_kernel_root);
            if (d != QK_ROOT_DOMAIN) {
                g_doms.domains[d].life = QK_LIFE_DYING;
                drain_dying_domains();
            } else {
                qk_ipc_domain_died(&g_ipc, d);
                qk_lease_domain_died(&g_leases, d);
                while (qk_lease_advance(&g_leases, &LEASE_HAL)) {}
                reclaim_domain_space(d);
                wake_ready_ipc_domains();
            }
        }
    }

    qk_arch_stop_timer();
    qk_arch_switch_root(g_kernel_root);
    qk_rt_put("QK-DONE");
    qk_rt_field("intact", bi_bundle_parse(image, (size_t)h.bundle_len, nullptr) == BI_OK ? 1u : 0u);
    qk_rt_field("reclaimed", g_reclaimed_pages);
    qk_rt_field("free", qk_frames_left(&g_frames));
    qk_rt_put("\r\n");
    qk_arch_power_off(g_level, false);
}
