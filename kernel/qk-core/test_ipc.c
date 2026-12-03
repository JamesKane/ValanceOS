// SPDX-License-Identifier: BSD-2-Clause
// Verification suite for kernel/qk-core/ipc.c: invariants + all 14 seeded flaws.
// Compile with -DQK_CHECK_FLAWS.
#include "qk_ipc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Helper: fresh 3-domain machine (0 = client A, 1 = server, 2 = client B) with 4 slots (1..3 usable).
typedef struct {
    QkDomainTable doms;
    QkIpc ipc;
    QkHandle ep;
    QkHandle sig;
    QkHandle ws;
} Env;

static void env_init(Env *e, enum QkIpcFlaw flaw) {
    qk_domains_init(&e->doms, 3, 0, 16);
    QkHandle c1 = {}, c2 = {};
    qk_domains_create(&e->doms, 0, 4, &c1);
    qk_domains_create(&e->doms, 0, 4, &c2);
    qk_ipc_init(&e->ipc, &e->doms, 8, 4); // slots 1, 2, 3
    e->ipc.flaw = flaw;

    qk_ipc_new_endpoint(&e->ipc, 1, &e->ep);
    qk_ipc_new_signal(&e->ipc, 1, &e->sig);
    qk_ipc_new_waitset(&e->ipc, 1, &e->ws);

    // Server (dom 1): slot 1 = Server EP, slot 2 = WaitSet, slot 3 = free (or Signal)
    qk_ipc_grant_server(&e->ipc, 1, 1, e->ep);
    qk_domain_grant(&e->doms, 1, 2, (QkCap){ .kind = QK_CAP_WAITSET, .target = e->ws });
    // Client A (dom 0): slot 1 = Client EP, slot 2 = Raiser
    qk_ipc_grant_client(&e->ipc, 0, 1, e->ep, 0xaa);
    qk_domain_grant(&e->doms, 0, 2, (QkCap){ .kind = QK_CAP_RAISER, .target = e->sig });
    // Client B (dom 2): slot 1 = Client EP
    qk_ipc_grant_client(&e->ipc, 2, 1, e->ep, 0xbb);
}

static uint32_t count_real_senders(const Env *e) {
    uint32_t n = 0;
    for (size_t d = 0; d < 3; ++d) {
        if (e->doms.domains[d].life != QK_LIFE_ALIVE) continue;
        for (size_t s = 1; s < 4; ++s) {
            QkCap c = e->doms.domains[d].caps[s];
            if (c.kind == QK_CAP_ENDPOINT_CLIENT && qk_handle_eq(c.target, e->ep)) ++n;
        }
    }
    return n;
}

static bool test_scenario(enum QkIpcFlaw flaw, const char **why) {
    // 1. Call + gift + server full table + reply + reserve check
    {
        Env e = {};
        env_init(&e, flaw);
        // Fill server slot 3 with a Signal so server has NO free slots
        qk_domain_grant(&e.doms, 1, 3, (QkCap){ .kind = QK_CAP_SIGNAL, .target = e.sig });
        // Client A calls with gift=slot 2 (Raiser). Client A has slot 3 free (reserved for reply).
        if (qk_ipc_call(&e.ipc, 0, 1, 42, 2) != QK_IPC_OK) {
            *why = "call failed";
            return false;
        }
        // Check GiftTakenAtCall: gift must still be in client A's slot 2 while queued
        if (e.doms.domains[0].caps[2].kind != QK_CAP_RAISER) {
            *why = "GiftTakenAtCall";
            return false;
        }
        // Server try_recv must return FULL and NOT drop gift
        uint16_t from = 0;
        uint64_t arg = 0;
        uint32_t gs = QK_NO_GIFT;
        if (qk_ipc_try_recv(&e.ipc, 1, 1, &from, &arg, &gs) != QK_IPC_FULL) {
            *why = "FullTableDropsGift";
            return false;
        }
        if (e.doms.domains[0].caps[2].kind != QK_CAP_RAISER) {
            *why = "FullTableDropsGift2";
            return false;
        }
        // Free server slot 3, then try_recv succeeds and moves gift without copying
        qk_ipc_close_cap(&e.ipc, 1, 3);
        if (qk_ipc_try_recv(&e.ipc, 1, 1, &from, &arg, &gs) != QK_IPC_OK || from != 0 || arg != 42 || gs != 3) {
            *why = "try_recv failed";
            return false;
        }
        if (e.doms.domains[0].caps[2].kind != QK_CAP_NONE) {
            *why = "GiftCopied";
            return false;
        }
        // Client A tries to fill its last slot while call is pending (reserved must block it? Here we test reply gift!)
        // Client A fills slot 2 (now free after gift moved). Slot 3 is still reserved!
        // With NoReserve, client A could also fill slot 3 if it tried to call/alloc; test directly:
        if (e.doms.domains[0].reserved_slots != 1) {
            *why = "NoReserve";
            return false;
        }
        // Server replies with the gift back
        if (qk_ipc_reply(&e.ipc, 1, 1, 99, gs) != QK_IPC_OK) {
            *why = "reply failed";
            return false;
        }
        bool ok = false;
        uint64_t val = 0;
        uint32_t rg = QK_NO_GIFT;
        if (qk_ipc_call_returned(&e.ipc, 0, &ok, &val, &rg) != QK_IPC_OK || !ok || val != 99 || rg == QK_NO_GIFT) {
            *why = "call_returned failed";
            return false;
        }
    }

    // 2. Dropped reply must answer caller with GONE
    {
        Env e = {};
        env_init(&e, flaw);
        qk_ipc_call(&e.ipc, 0, 1, 1, QK_NO_GIFT);
        qk_ipc_try_recv(&e.ipc, 1, 1, nullptr, nullptr, nullptr);
        qk_ipc_drop_reply(&e.ipc, 1, 1);
        if (e.ipc.thr[0] != QK_THR_ANSWERED_GONE) {
            *why = "DroppedReplyLeavesCaller";
            return false;
        }
    }

    // 3. Server death must answer queued and active callers
    {
        Env e = {};
        env_init(&e, flaw);
        qk_ipc_call(&e.ipc, 0, 1, 1, QK_NO_GIFT);
        qk_ipc_try_recv(&e.ipc, 1, 1, nullptr, nullptr, nullptr);
        qk_ipc_call(&e.ipc, 2, 1, 2, QK_NO_GIFT);
        e.doms.domains[1].life = QK_LIFE_FREE;
        qk_ipc_domain_died(&e.ipc, 1);
        if (e.ipc.thr[0] != QK_THR_ANSWERED_GONE || e.ipc.thr[2] != QK_THR_ANSWERED_GONE) {
            *why = "DeathLeavesCallers";
            return false;
        }
    }

    // 4. Stale reply must not land on a respawned occupant of caller's slot
    {
        Env e = {};
        env_init(&e, flaw);
        qk_ipc_call(&e.ipc, 2, 1, 1, QK_NO_GIFT);
        qk_ipc_try_recv(&e.ipc, 1, 1, nullptr, nullptr, nullptr);
        // Client B dies and slot 2 is reused with new generation
        e.doms.domains[2].life = QK_LIFE_FREE;
        qk_ipc_domain_died(&e.ipc, 2);
        QkHandle c2 = {};
        qk_domains_create(&e.doms, 0, 1, &c2);
        if (qk_ipc_reply(&e.ipc, 1, 1, 7, QK_NO_GIFT) != QK_IPC_STALE) {
            *why = "ReplyNoGeneration";
            return false;
        }
    }

    // 5. In-flight client cap counting + DeathKeepsSenders + WatchMissesPast
    {
        Env e = {};
        env_init(&e, flaw);
        // Client A sends its own Client EP cap (slot 1) in flight
        qk_ipc_call(&e.ipc, 0, 1, 1, 1);
        QkObject *epo = qk_obj_deref(&e.ipc, e.ep);
        if (epo->ep.senders != count_real_senders(&e)) {
            *why = "InFlightNotCounted";
            return false;
        }
        // Both clients die
        e.doms.domains[0].life = QK_LIFE_FREE;
        qk_ipc_domain_died(&e.ipc, 0);
        e.doms.domains[2].life = QK_LIFE_FREE;
        qk_ipc_domain_died(&e.ipc, 2);
        if (epo->ep.senders != 0) {
            *why = "DeathKeepsSenders";
            return false;
        }
        // Server watches endpoint for NoSenders AFTER all senders already died
        qk_ipc_watch(&e.ipc, 1, 2, 1, 0x77);
        bool got = false;
        uint64_t key = 0;
        qk_ipc_wait(&e.ipc, 1, 2, 0, &got, &key);
        if (!got || key != 0x77) {
            *why = "WatchMissesPast";
            return false;
        }
    }

    // 6. WaitSet: wake on raise, coalescing, queued reset, unwatch scrubs queue
    {
        Env e = {};
        env_init(&e, flaw);
        qk_domain_grant(&e.doms, 1, 3, (QkCap){ .kind = QK_CAP_SIGNAL, .target = e.sig });
        qk_ipc_watch(&e.ipc, 1, 2, 3, 0x55);

        // Coalescing: raise twice -> ready_len must stay 1
        qk_ipc_raise(&e.ipc, 0, 2);
        qk_ipc_raise(&e.ipc, 0, 2);
        QkObject *wso = qk_obj_deref(&e.ipc, e.ws);
        if (wso->ws.ready_len != 1) {
            *why = "NoCoalesce";
            return false;
        }

        // Take once, then raise again -> must deliver second time (QueuedStaysSet)
        bool got = false;
        uint64_t key = 0;
        qk_ipc_wait(&e.ipc, 1, 2, 0, &got, &key);
        if (!got || key != 0x55) {
            *why = "wait1 failed";
            return false;
        }
        qk_ipc_raise(&e.ipc, 0, 2);
        qk_ipc_wait(&e.ipc, 1, 2, 0, &got, &key);
        if (!got || key != 0x55) {
            *why = "QueuedStaysSet";
            return false;
        }

        // Park then raise -> must wake (NoWakeOnRaise)
        qk_ipc_wait(&e.ipc, 1, 2, 100, &got, &key);
        if (got || e.ipc.thr[1] != QK_THR_PARKED) {
            *why = "did not park";
            return false;
        }
        qk_ipc_raise(&e.ipc, 0, 2);
        if (e.ipc.thr[1] != QK_THR_WOKEN) {
            *why = "NoWakeOnRaise";
            return false;
        }
        qk_ipc_wait_resume(&e.ipc, 1, &got, &key);
        if (!got || key != 0x55) {
            *why = "resume failed";
            return false;
        }

        // Raise then unwatch -> queued entry must be removed (RemoveLeavesQueued)
        qk_ipc_raise(&e.ipc, 0, 2);
        qk_ipc_unwatch(&e.ipc, 1, 2, 0x55);
        if (wso->ws.ready_len != 0) {
            *why = "RemoveLeavesQueued";
            return false;
        }
    }

    // 7. Death by the real teardown path, as the kernel runs it: kill, then reap until
    //    done. The dying client's cap must be uncounted before its table is wiped.
    {
        Env e = {};
        env_init(&e, flaw);
        qk_ipc_watch(&e.ipc, 1, 2, 1, 0x77);
        qk_ipc_close_cap(&e.ipc, 0, 1);
        e.doms.domains[2].life = QK_LIFE_DYING;
        while (qk_ipc_reap(&e.ipc, nullptr)) {}
        QkObject *epo = qk_obj_deref(&e.ipc, e.ep);
        QkObject *wso = qk_obj_deref(&e.ipc, e.ws);
        if (e.doms.domains[2].life != QK_LIFE_FREE || epo->ep.senders != 0 || wso->ws.ready_len != 1) {
            *why = "DeathKeepsSenders (teardown path)";
            return false;
        }
    }

    return true;
}

// Behaviours with no seeded flaw of their own yet. Each was a defect found in review.
static bool test_fixed(const char **why) {
    // Closing the server cap answers everyone waiting, and later calls are refused.
    {
        Env e = {};
        env_init(&e, QK_IFLAW_NONE);
        uint16_t from = 0;
        qk_ipc_call(&e.ipc, 0, 1, 1, QK_NO_GIFT);
        qk_ipc_try_recv(&e.ipc, 1, 1, &from, nullptr, nullptr);
        qk_ipc_call(&e.ipc, 2, 1, 2, QK_NO_GIFT);
        if (qk_ipc_close_cap(&e.ipc, 1, 1) != QK_IPC_OK ||
            e.ipc.thr[0] != QK_THR_ANSWERED_GONE || e.ipc.thr[2] != QK_THR_ANSWERED_GONE) {
            *why = "closing the server cap left a caller waiting";
            return false;
        }
        bool ok = true;
        qk_ipc_call_returned(&e.ipc, 0, &ok, nullptr, nullptr);
        if (ok || qk_ipc_call(&e.ipc, 0, 1, 3, QK_NO_GIFT) != QK_IPC_GONE) {
            *why = "a call was accepted on an endpoint with no server";
            return false;
        }
    }
    // A server dying takes its endpoint with it, whoever later lives at its index.
    {
        Env e = {};
        env_init(&e, QK_IFLAW_NONE);
        e.doms.domains[1].life = QK_LIFE_DYING;
        while (qk_ipc_reap(&e.ipc, nullptr)) {}
        QkHandle again = {};
        if (qk_domains_create(&e.doms, 0, 1, &again) != QK_DOM_OK || again.index != 1 ||
            qk_ipc_call(&e.ipc, 0, 1, 1, QK_NO_GIFT) != QK_IPC_GONE) {
            *why = "a dead endpoint came back when its server's index was reused";
            return false;
        }
    }
    // One key, one member.
    {
        Env e = {};
        env_init(&e, QK_IFLAW_NONE);
        qk_domain_grant(&e.doms, 1, 3, (QkCap){ .kind = QK_CAP_SIGNAL, .target = e.sig });
        if (qk_ipc_watch(&e.ipc, 1, 2, 3, 5) != QK_IPC_OK || qk_ipc_watch(&e.ipc, 1, 2, 1, 5) != QK_IPC_BUSY) {
            *why = "two members took one key";
            return false;
        }
    }
    // A waiter is woken only by the WaitSet it sleeps on.
    {
        Env e = {};
        env_init(&e, QK_IFLAW_NONE);
        QkHandle other = {};
        qk_ipc_new_waitset(&e.ipc, 1, &other);
        qk_domain_close_cap(&e.doms, 1, 1, nullptr);
        qk_domain_grant(&e.doms, 1, 1, (QkCap){ .kind = QK_CAP_WAITSET, .target = other });
        qk_domain_grant(&e.doms, 1, 3, (QkCap){ .kind = QK_CAP_SIGNAL, .target = e.sig });
        qk_ipc_watch(&e.ipc, 1, 1, 3, 9); // the other set watches the signal
        bool got = true;
        qk_ipc_wait(&e.ipc, 1, 2, 0, &got, nullptr); // and the server sleeps on the first
        qk_ipc_raise(&e.ipc, 0, 2);
        if (got || e.ipc.thr[1] != QK_THR_PARKED) {
            *why = "a waiter was woken by a WaitSet it wasn't sleeping on";
            return false;
        }
    }
    // Domain numbers out of range are refused, not used as indices.
    {
        Env e = {};
        env_init(&e, QK_IFLAW_NONE);
        if (qk_ipc_drop_reply(&e.ipc, 64, 1) != QK_IPC_DEAD || qk_ipc_call_returned(&e.ipc, 64, nullptr, nullptr, nullptr) != QK_IPC_DEAD ||
            qk_ipc_wait_resume(&e.ipc, 64, nullptr, nullptr) != QK_IPC_DEAD || qk_ipc_wait_timeout(&e.ipc, 64) != QK_IPC_DEAD) {
            *why = "an out-of-range domain was not refused";
            return false;
        }
    }
    return true;
}

int main(void) {
    const char *why = nullptr;
    if (!test_scenario(QK_IFLAW_NONE, &why)) {
        fprintf(stderr, "ipc checker FAIL on clean model: %s\n", why);
        return 1;
    }
    if (!test_fixed(&why)) {
        fprintf(stderr, "ipc checker FAIL: %s\n", why);
        return 1;
    }
    printf("ipc checker: clean model holds\n");

    static const struct {
        enum QkIpcFlaw f;
        const char *name;
    } FLAWS[] = {
        { QK_IFLAW_GIFT_TAKEN_AT_CALL, "GiftTakenAtCall" },
        { QK_IFLAW_GIFT_COPIED, "GiftCopied" },
        { QK_IFLAW_DEATH_LEAVES_CALLERS, "DeathLeavesCallers" },
        { QK_IFLAW_DROPPED_REPLY_LEAVES_CALLER, "DroppedReplyLeavesCaller" },
        { QK_IFLAW_REPLY_NO_GENERATION, "ReplyNoGeneration" },
        { QK_IFLAW_NO_RESERVE, "NoReserve" },
        { QK_IFLAW_FULL_TABLE_DROPS_GIFT, "FullTableDropsGift" },
        { QK_IFLAW_NO_WAKE_ON_RAISE, "NoWakeOnRaise" },
        { QK_IFLAW_QUEUED_STAYS_SET, "QueuedStaysSet" },
        { QK_IFLAW_NO_COALESCE, "NoCoalesce" },
        { QK_IFLAW_REMOVE_LEAVES_QUEUED, "RemoveLeavesQueued" },
        { QK_IFLAW_IN_FLIGHT_NOT_COUNTED, "InFlightNotCounted" },
        { QK_IFLAW_DEATH_KEEPS_SENDERS, "DeathKeepsSenders" },
        { QK_IFLAW_WATCH_MISSES_PAST, "WatchMissesPast" },
    };
    for (size_t i = 0; i < sizeof(FLAWS) / sizeof(FLAWS[0]); ++i) {
        if (test_scenario(FLAWS[i].f, &why)) {
            fprintf(stderr, "ipc checker FAIL: missed seeded flaw %s!\n", FLAWS[i].name);
            return 1;
        }
    }
    printf("ipc checker: all 14 of 14 seeded flaws caught\n");
    return 0;
}
