// SPDX-License-Identifier: BSD-2-Clause
// Verification suite for kernel/qk-core/lease.c: Sky1/Q8B/K3/Pool scenarios +
// all 17 kernel-side seeded flaws. Compile with -DQK_CHECK_FLAWS.
#include "qk_lease.h"
#include <stdio.h>
#include <string.h>

typedef struct {
    bool mapped[4];
    bool tlb_dirty[4];
    bool stream_on[4];
    bool stream_draining[4];
    bool peer_ack[2];
    bool iommu[4][4];
    bool freed[4];
} FakeHal;

static void fh_map(void *c, uint8_t w) {
    ((FakeHal *)c)->mapped[w] = true;
    ((FakeHal *)c)->tlb_dirty[w] = true;
}
static void fh_unmap(void *c, uint8_t w) { ((FakeHal *)c)->mapped[w] = false; }
static bool fh_tlb_clean(void *c, uint8_t w) { return !((FakeHal *)c)->tlb_dirty[w]; }
static void fh_s_en(void *c, uint8_t s) { ((FakeHal *)c)->stream_on[s] = true; }
static void fh_s_ab(void *c, uint8_t s) {
    ((FakeHal *)c)->stream_on[s] = false;
    ((FakeHal *)c)->stream_draining[s] = true;
}
static bool fh_s_dr(void *c, uint8_t s) { return !((FakeHal *)c)->stream_draining[s]; }
static void fh_p_stop(void *c, uint8_t p) {
    (void)c;
    (void)p;
}
static bool fh_p_done(void *c, uint8_t p) { return ((FakeHal *)c)->peer_ack[p]; }
static void fh_imap(void *c, uint8_t s, uint8_t m) { ((FakeHal *)c)->iommu[s][m] = true; }
static void fh_iunmap(void *c, uint8_t s, uint8_t m) { ((FakeHal *)c)->iommu[s][m] = false; }
static void fh_free(void *c, uint8_t m) { ((FakeHal *)c)->freed[m] = true; }

static QkLeaseHal make_hal(FakeHal *fh) {
    return (QkLeaseHal){
        .ctx = fh,
        .map = fh_map,
        .unmap = fh_unmap,
        .tlb_clean = fh_tlb_clean,
        .stream_enable = fh_s_en,
        .stream_abort = fh_s_ab,
        .stream_drained = fh_s_dr,
        .peer_stop = fh_p_stop,
        .peer_stopped = fh_p_done,
        .iommu_map = fh_imap,
        .iommu_unmap = fh_iunmap,
        .free_mem = fh_free,
    };
}

static bool test_all_scenarios(enum QkLeaseFlaw flaw, const char **why) {
    static constexpr uint8_t NO_PAR[QK_LEASE_PARENTS] = { QK_NO_LEASE, QK_NO_LEASE, QK_NO_LEASE, QK_NO_LEASE };

    // 1. Hierarchical cascade, TLB wait, stream drain wait, mint-while-ending, clear-before-children
    {
        QkLeaseGraph g = {};
        FakeHal fh = {};
        QkLeaseHal hal = make_hal(&fh);
        qk_lease_init(&g);
        g.flaw = flaw;
        qk_lease_mint(&g, 0, 1, 2, NO_PAR);
        uint8_t p0[QK_LEASE_PARENTS] = { 0, QK_NO_LEASE, QK_NO_LEASE, QK_NO_LEASE };
        qk_lease_mint(&g, 1, 2, 3, p0);
        qk_lease_mint_window(&g, 0, 1, &hal);
        qk_lease_mint_stream(&g, 0, 1, &hal);
        g.mems[0] = (QkMem){ .live = true, .holders = (1ULL << 3), .lent = 0 };
        qk_lease_lend(&g, 0, 0, 3, &hal);

        // Provider 1 asks to end lease 0 -> must cascade to lease 1
        qk_lease_end(&g, 0, 1);
        if (g.leases[1].state != QK_LS_QUIESCING) {
            *why = "NoCascade";
            return false;
        }
        // Cannot mint window while ending
        if (qk_lease_mint_window(&g, 1, 1, &hal) == QK_LE_OK) {
            *why = "MintWhileEnding";
            return false;
        }
        // Holder 3 releases lease 1 -> must NOT trust holder (window must still be LIVE until unmapped)
        qk_lease_release(&g, 1, 3);
        if (g.windows[0].state != QK_DEP_LIVE) {
            *why = "ReleaseTrustsHolder";
            return false;
        }
        // Step 1: unmap window 0 -> must enter STOPPING while tlb_dirty
        qk_lease_advance(&g, &hal);
        if (g.windows[0].state != QK_DEP_STOPPING) {
            *why = "NoTlbWait";
            return false;
        }
        fh.tlb_dirty[0] = false;
        qk_lease_advance(&g, &hal); // window 0 -> GONE
        // Step 3: abort stream 0 -> must enter STOPPING and stay STOPPING while draining
        qk_lease_advance(&g, &hal);
        if (g.streams[0].state != QK_DEP_STOPPING) {
            *why = "NoDrainWait";
            return false;
        }
        qk_lease_advance(&g, &hal);
        if (g.streams[0].state != QK_DEP_STOPPING) {
            *why = "NoDrainWait";
            return false;
        }
        // Cannot lend to dead/stopping stream
        g.mems[1] = (QkMem){ .live = true, .holders = (1ULL << 3), .lent = 0 };
        if (qk_lease_lend(&g, 0, 1, 3, &hal) == QK_LE_OK) {
            *why = "LendToDeadStream";
            return false;
        }
        // Holder 3 closes mem 0 while still lent -> must NOT free while lent!
        qk_lease_close_mem(&g, 0, 3);
        qk_lease_advance(&g, &hal);
        if (fh.freed[0]) {
            *why = "FreeWhileLent";
            return false;
        }
        // Expire lease 0 while lease 1 still draining -> lease 0 must NOT become CLEAR before child 1 ends
        qk_lease_expire(&g, 0);
        if (g.leases[0].state != QK_LS_SEVERING) {
            *why = "NoDeadline";
            return false;
        }
        qk_lease_advance(&g, &hal);
        if (g.leases[0].state == QK_LS_CLEAR) {
            *why = "ClearBeforeChildren";
            return false;
        }
        // Drain finishes -> loans collected, lease 1 becomes CLEAR
        fh.stream_draining[0] = false;
        while (qk_lease_advance(&g, &hal)) {}
        if (!fh.freed[0] || g.leases[1].state != QK_LS_CLEAR) {
            *why = "drain finish failed";
            return false;
        }
        // Provider 2 blocks on CLEAR -> expire must force lease 1 to ENDED
        qk_lease_expire(&g, 1);
        if (g.leases[1].state != QK_LS_ENDED) {
            *why = "ProviderBlocks";
            return false;
        }
    }

    // 2. Domain death severing + multi-holder memory + multi-stream loans (Frame Pool)
    {
        QkLeaseGraph g = {};
        FakeHal fh = {};
        QkLeaseHal hal = make_hal(&fh);
        qk_lease_init(&g);
        g.flaw = flaw;
        qk_lease_mint(&g, 0, 1, 2, NO_PAR);
        qk_lease_mint_stream(&g, 0, 0, &hal);
        qk_lease_mint_stream(&g, 1, 0, &hal);
        g.mems[0] = (QkMem){ .live = true, .holders = (1ULL << 2) | (1ULL << 3), .lent = 0 };
        qk_lease_lend(&g, 0, 0, 2, &hal);
        qk_lease_lend(&g, 1, 0, 3, &hal);
        if (g.mems[0].lent != ((1u << 0) | (1u << 1))) {
            *why = "SecondLendReplaces";
            return false;
        }
        // Domain 2 dies: lease 0 must start severing, AND mem 0 must keep domain 3 as holder!
        qk_lease_domain_died(&g, 2);
        if (g.leases[0].state != QK_LS_SEVERING) {
            *why = "DeathKeepsDependents";
            return false;
        }
        if ((g.mems[0].holders & (1ULL << 3)) == 0) {
            *why = "FreeOnAnyDeath";
            return false;
        }
        // Stream 0 drains while stream 1 is still stopping -> stream 0 must NOT collect stream 1's loan!
        qk_lease_advance(&g, &hal); // stream 0 -> STOPPING
        fh.stream_draining[0] = false;
        qk_lease_advance(&g, &hal); // stream 0 -> GONE, collects ONLY stream 0
        if ((g.mems[0].lent & (1u << 1)) == 0) {
            *why = "CollectAllMembers";
            return false;
        }
    }

    // 3. Unconfined Master (Loose stream) + foreign peer (Pinned lease + parent honors pin)
    {
        QkLeaseGraph g = {};
        FakeHal fh = {};
        QkLeaseHal hal = make_hal(&fh);
        qk_lease_init(&g);
        g.flaw = flaw;
        qk_lease_mint(&g, 0, 1, 2, NO_PAR);
        uint8_t p0[QK_LEASE_PARENTS] = { 0, QK_NO_LEASE, QK_NO_LEASE, QK_NO_LEASE };
        qk_lease_mint(&g, 1, 2, 3, p0);
        g.unconfined[0] = true;
        qk_lease_mint_stream(&g, 0, 1, &hal);
        qk_lease_attach_peer(&g, 0, 1);

        qk_lease_end(&g, 0, 1);
        qk_lease_expire(&g, 0);
        while (qk_lease_advance(&g, &hal)) {}
        if (g.streams[0].state != QK_DEP_LOOSE) {
            *why = "WaitForUnconfined";
            return false;
        }
        if (g.peers[0].state != QK_DEP_STOPPING) {
            *why = "ForcePeer";
            return false;
        }
        if (g.leases[1].state != QK_LS_PINNED) {
            *why = "child not pinned";
            return false;
        }
        if (g.leases[0].state != QK_LS_PINNED) {
            *why = "ParentIgnoresPin";
            return false;
        }
        // Peer finally acks -> both unpin and become CLEAR
        fh.peer_ack[0] = true;
        while (qk_lease_advance(&g, &hal)) {}
        if (g.leases[1].state != QK_LS_CLEAR) {
            *why = "unpin failed";
            return false;
        }
        qk_lease_provider_done(&g, 1, 2, true, &hal);
        if (g.streams[0].state != QK_DEP_GONE) {
            *why = "reset did not clear loose stream";
            return false;
        }
    }

    return true;
}

int main(void) {
    const char *why = nullptr;
    if (!test_all_scenarios(QK_LFLAW_NONE, &why)) {
        fprintf(stderr, "lease checker FAIL on clean model: %s\n", why);
        return 1;
    }
    printf("lease checker: clean model holds\n");

    static const struct {
        enum QkLeaseFlaw f;
        const char *name;
    } FLAWS[] = {
        { QK_LFLAW_NO_TLB_WAIT, "NoTlbWait" },
        { QK_LFLAW_NO_DRAIN_WAIT, "NoDrainWait" },
        { QK_LFLAW_MINT_WHILE_ENDING, "MintWhileEnding" },
        { QK_LFLAW_NO_CASCADE, "NoCascade" },
        { QK_LFLAW_CLEAR_BEFORE_CHILDREN, "ClearBeforeChildren" },
        { QK_LFLAW_FREE_WHILE_LENT, "FreeWhileLent" },
        { QK_LFLAW_DEATH_KEEPS_DEPENDENTS, "DeathKeepsDependents" },
        { QK_LFLAW_RELEASE_TRUSTS_HOLDER, "ReleaseTrustsHolder" },
        { QK_LFLAW_NO_DEADLINE, "NoDeadline" },
        { QK_LFLAW_LEND_TO_DEAD_STREAM, "LendToDeadStream" },
        { QK_LFLAW_FORCE_PEER, "ForcePeer" },
        { QK_LFLAW_WAIT_FOR_UNCONFINED, "WaitForUnconfined" },
        { QK_LFLAW_PARENT_IGNORES_PIN, "ParentIgnoresPin" },
        { QK_LFLAW_SECOND_LEND_REPLACES, "SecondLendReplaces" },
        { QK_LFLAW_COLLECT_ALL_MEMBERS, "CollectAllMembers" },
        { QK_LFLAW_FREE_ON_ANY_DEATH, "FreeOnAnyDeath" },
        { QK_LFLAW_PROVIDER_BLOCKS, "ProviderBlocks" },
    };
    for (size_t i = 0; i < sizeof(FLAWS) / sizeof(FLAWS[0]); ++i) {
        if (test_all_scenarios(FLAWS[i].f, &why)) {
            fprintf(stderr, "lease checker FAIL: missed seeded flaw %s!\n", FLAWS[i].name);
            return 1;
        }
    }
    printf("lease checker: all 17 of 17 seeded flaws caught\n");
    return 0;
}
