#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Verifies that all 89 seeded flaws in the kernel core and in vcore's sessions are
caught by test_domains, test_ipc, test_lease and test_session, without cluttering
production C sources with flaw hooks. Mutates isolated copies in a temporary directory
and never edits the working tree. Run from the repository root.

The unmutated suites must pass first. A flaw counts as caught only when its suite
exits 1 and reports the violation, and for a suite with a search only when the search is
what reports it: scripted cases beside it mustn't stand in for it. A crash, a timeout,
an unfinished search or any other ending is an error, since no check was shown to fail.

HOST_CC, HOST_CFLAGS and HOST_LDFLAGS are read from the environment, as the
Makefile sets them."""
import concurrent.futures
import os
import shlex
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CC = shlex.split(os.environ.get("HOST_CC", "gcc"))
# -Werror is dropped: a mutation may leave a helper or a variable unused.
CFLAGS = [f for f in shlex.split(os.environ.get("HOST_CFLAGS", "-std=c23 -O2"))
          if f != "-Werror" and not f.startswith("-Werror=")]
LDFLAGS = shlex.split(os.environ.get("HOST_LDFLAGS", ""))
# Under the sanitizers the ipc search takes about 35 s and the session search about 100 s
# alone, and several times that with a mutant on every core. A missed flaw runs all of it.
TIMEOUT_S = 600

# Each suite's objects, as in the Makefile's TEST_*_SRCS.
SUITES = {
    "domains": ("kernel/qk-core/domains.c", "kernel/qk-core/test_domains.c"),
    "ipc": ("kernel/qk-core/domains.c", "kernel/qk-core/ipc.c", "kernel/qk-core/test_ipc.c"),
    "lease": ("kernel/qk-core/lease.c", "kernel/qk-core/test_lease.c"),
    "session": ("lib/vcore/wire.c", "lib/vcore/session.c", "lib/vcore/test_session.c"),
}
# Where a suite's report must come from: scripted cases beside a search mustn't
# stand in for it.
SEARCHED = ("ipc", "session")

# Each entry: (name, suite, rel_src, [(old, new), ...])
FLAWS = [
    # ---- domains.c (9) ------------------------------------------------------
    ("FreeChild", "domains", "kernel/qk-core/domains.c", [
        ("t->domains[parent].budget -= grant;", "/* FreeChild */"),
    ]),
    ("KillSkipsChildren", "domains", "kernel/qk-core/domains.c", [
        ("if (c == d || t->domains[c].life == QK_LIFE_FREE || t->domains[c].parent != (uint16_t)d) continue;\n"
         "            waiting = true;",
         "if (c == d || t->domains[c].life == QK_LIFE_FREE || t->domains[c].parent != (uint16_t)d) continue;\n"
         "            t->domains[c].parent = t->domains[d].parent; continue;\n"
         "            waiting = true;"),
    ]),
    ("RefundPinAtDeath", "domains", "kernel/qk-core/domains.c", [
        ("t->pins[p].owner = parent;",
         "++t->domains[parent].budget; t->pins[p].owner = parent;"),
    ]),
    ("ChargeDiesWithDomain", "domains", "kernel/qk-core/domains.c", [
        ("t->pins[p].owner = parent;",
         "t->pins[p].active = false;"),
    ]),
    ("CreateWhileDying", "domains", "kernel/qk-core/domains.c", [
        ("if (d >= t->cap_domains) return false;\n    uint16_t at = d;",
         "if (d >= t->cap_domains) return false;\n    return t->domains[d].life != QK_LIFE_FREE;\n    uint16_t at = d;"),
    ]),
    ("NoGeneration", "domains", "kernel/qk-core/domains.c", [
        ("if (x->generation != cap.gen) return QK_DOM_STALE;",
         "/* NoGeneration */"),
    ]),
    ("UnpinKeepsCharge", "domains", "kernel/qk-core/domains.c", [
        ("t->pins[pin].active = false;",
         "/* UnpinKeepsCharge */"),
    ]),
    ("AnyoneKills", "domains", "kernel/qk-core/domains.c", [
        ("if (x->parent != by) return QK_DOM_NOT_PARENT;",
         "/* AnyoneKills */"),
    ]),
    ("GenerationWraps", "domains", "kernel/qk-core/domains.c", [
        ("if (t->domains[s].generation == QK_GEN_LAST) continue;",
         "/* GenerationWraps */"),
    ]),

    # ---- ipc.c (26) ---------------------------------------------------------
    ("GiftTakenAtCall", "ipc", "kernel/qk-core/ipc.c", [
        ('#include "qk_ipc.h"\n',
         '#include "qk_ipc.h"\nstatic bool g_has_limbo;\nstatic QkCap g_limbo;\n'),
        ("ipc->q_prev[i] = QK_NO_DOM;\n    }",
         "ipc->q_prev[i] = QK_NO_DOM;\n    }\n    g_has_limbo = false;"),
        ("ipc->doms->domains[from].caps[gift_slot].in_flight = true;",
         "g_limbo = ipc->doms->domains[from].caps[gift_slot]; g_has_limbo = true; "
         "ipc->doms->domains[from].caps[gift_slot] = (QkCap){}; m.has_gift = false;"),
        ("ipc->doms->domains[idx].caps[m.gift_slot] = (QkCap){};\n    }\n\n    q_unlink(ipc, ep, idx);",
         "ipc->doms->domains[idx].caps[m.gift_slot] = (QkCap){};\n    } else if (g_has_limbo) {\n"
         "        if (!find_free_slot(ipc, srv, &dst_slot)) return QK_IPC_FULL;\n"
         "        ipc->doms->domains[srv].caps[dst_slot] = g_limbo;\n"
         "        g_has_limbo = false;\n"
         "    }\n\n    q_unlink(ipc, ep, idx);"),
        ("ipc->call[dom].active = false;\n    }",
         "ipc->call[dom].active = false;\n        g_has_limbo = false;\n    }"),
    ]),
    ("GiftCopied", "ipc", "kernel/qk-core/ipc.c", [
        ("ipc->doms->domains[idx].caps[m.gift_slot] = (QkCap){};",
         "ipc->doms->domains[idx].caps[m.gift_slot].in_flight = false; "
         "if (held.kind == QK_CAP_ENDPOINT_CLIENT) { QkEndpointObj *t = ep_of(ipc, held.target); if (t) ++t->senders; }"),
    ]),
    ("DeathLeavesCallers", "ipc", "kernel/qk-core/ipc.c", [
        ("ipc->doms->domains[dom].caps[s] = (QkCap){};\n        drop_cap(ipc, c);",
         "ipc->doms->domains[dom].caps[s] = (QkCap){};\n"
         "        if (c.kind == QK_CAP_ENDPOINT_SERVER) { QkEndpointObj *ep = ep_of(ipc, c.target); "
         "if (ep) ep->active.active = false; } else { drop_cap(ipc, c); }"),
    ]),
    ("DroppedReplyLeavesCaller", "ipc", "kernel/qk-core/ipc.c", [
        ("fail_call(ipc, m);\n    return QK_IPC_OK;",
         "return QK_IPC_OK;"),
    ]),
    ("ReplyNoGeneration", "ipc", "kernel/qk-core/ipc.c", [
        ("if (!dom_alive(ipc, to) || ipc->doms->domains[to].generation != m.gen) {\n"
         "        return QK_IPC_STALE;\n"
         "    }",
         "/* ReplyNoGeneration */"),
    ]),
    ("NoReserve", "ipc", "kernel/qk-core/ipc.c", [
        ("if (!find_free_slot(ipc, from, nullptr)) return QK_IPC_FULL;\n"
         "    ++ipc->doms->domains[from].reserved_slots;",
         "/* NoReserve */"),
        ("if (ipc->doms->domains[to].reserved_slots > 0) {\n"
         "        --ipc->doms->domains[to].reserved_slots;\n"
         "    }\n    ipc->thr[to] = QK_THR_ANSWERED_GONE;",
         "ipc->thr[to] = QK_THR_ANSWERED_GONE;"),
        ("if (ipc->doms->domains[to].reserved_slots > 0) {\n"
         "        --ipc->doms->domains[to].reserved_slots;\n"
         "    }\n    ipc->thr[to] = QK_THR_ANSWERED_OK;",
         "ipc->thr[to] = QK_THR_ANSWERED_OK;"),
    ]),
    ("FullTableDropsGift", "ipc", "kernel/qk-core/ipc.c", [
        ("// The call keeps its place at the head until the server makes room.\n"
         "            return QK_IPC_FULL;",
         "ipc->doms->domains[idx].caps[m.gift_slot] = (QkCap){}; q_unlink(ipc, ep, idx); "
         "m.has_gift = false; ep->active = m; "
         "if (held.kind == QK_CAP_ENDPOINT_CLIENT) lose_sender(ipc, held.target); "
         "if (out_from) *out_from = m.from; if (out_arg) *out_arg = m.arg; return QK_IPC_OK;"),
    ]),
    ("NoWakeOnRaise", "ipc", "kernel/qk-core/ipc.c", [
        ("if (w < ipc->doms->cap_domains && ipc->thr[w] == QK_THR_PARKED) {\n"
         "        ipc->thr[w] = QK_THR_WOKEN;\n"
         "    }",
         "(void)w;"),
    ]),
    ("QueuedStaysSet", "ipc", "kernel/qk-core/ipc.c", [
        ("ws->members[m].queued = false;",
         "/* QueuedStaysSet */"),
    ]),
    ("NoCoalesce", "ipc", "kernel/qk-core/ipc.c", [
        ("if (mem->queued) return;",
         "/* NoCoalesce */"),
    ]),
    ("RemoveLeavesQueued", "ipc", "kernel/qk-core/ipc.c", [
        ("size_t w = 0;\n"
         "    for (size_t r = 0; r < ws->ready_len; ++r) {\n"
         "        if (ws->ready[r] != mem.key) ws->ready[w++] = ws->ready[r];\n"
         "    }\n"
         "    ws->ready_len = w;",
         "/* RemoveLeavesQueued */"),
    ]),
    ("InFlightNotCounted", "ipc", "kernel/qk-core/ipc.c", [
        ("ipc->doms->domains[from].caps[gift_slot].in_flight = true;",
         "ipc->doms->domains[from].caps[gift_slot].in_flight = true; "
         "if (ipc->doms->domains[from].caps[gift_slot].kind == QK_CAP_ENDPOINT_CLIENT) "
         "lose_sender(ipc, ipc->doms->domains[from].caps[gift_slot].target);"),
        ("ipc->doms->domains[idx].caps[m.gift_slot] = (QkCap){};",
         "ipc->doms->domains[idx].caps[m.gift_slot] = (QkCap){}; "
         "if (held.kind == QK_CAP_ENDPOINT_CLIENT) { QkEndpointObj *t = ep_of(ipc, held.target); if (t) ++t->senders; }"),
        ("ipc->doms->domains[to].caps[m.gift_slot].in_flight = false;",
         "QkCap *c = &ipc->doms->domains[to].caps[m.gift_slot]; c->in_flight = false; "
         "if (c->kind == QK_CAP_ENDPOINT_CLIENT) { QkEndpointObj *t = ep_of(ipc, c->target); if (t) ++t->senders; }"),
        ("ipc->doms->domains[dom].caps[s] = (QkCap){};\n        drop_cap(ipc, c);",
         "ipc->doms->domains[dom].caps[s] = (QkCap){};\n"
         "        if (!(c.kind == QK_CAP_ENDPOINT_CLIENT && c.in_flight)) drop_cap(ipc, c);"),
    ]),
    ("DeathKeepsSenders", "ipc", "kernel/qk-core/ipc.c", [
        ("ipc->doms->domains[dom].caps[s] = (QkCap){};\n        drop_cap(ipc, c);",
         "ipc->doms->domains[dom].caps[s] = (QkCap){};\n"
         "        if (c.kind != QK_CAP_ENDPOINT_CLIENT) drop_cap(ipc, c);"),
    ]),
    ("WatchMissesPast", "ipc", "kernel/qk-core/ipc.c", [
        ("if (already_happened) {\n        ws_fire_member(ipc, ws, slot);\n    }",
         "(void)already_happened;"),
    ]),
    ("LastCallerFirst", "ipc", "kernel/qk-core/ipc.c", [
        ("uint16_t idx = ep->q_head;",
         "uint16_t idx = ep->q_tail;"),
    ]),
    ("CallWakesNobody", "ipc", "kernel/qk-core/ipc.c", [
        ("fire(ipc, ep->on_call);",
         "/* CallWakesNobody */"),
    ]),
    ("ObjectNeverFreed", "ipc", "kernel/qk-core/ipc.c", [
        ("if (!o) return;\n    uint32_t gen = o->gen;",
         "(void)o; return;\n    uint32_t gen = o->gen;"),
    ]),

    ("SecondWatcher", "ipc", "kernel/qk-core/ipc.c", [
        ("if (ref->on) return QK_IPC_BUSY;", "/* SecondWatcher */"),
    ]),
    ("UnlinkKeepsBackLink", "ipc", "kernel/qk-core/ipc.c", [
        ("else ipc->q_prev[after] = before;", "/* UnlinkKeepsBackLink */"),
    ]),
    ("EndedWaitSetKeepsRefs", "ipc", "kernel/qk-core/ipc.c", [
        ("for (size_t m = 0; m < QK_WS_MAX_MEMBERS; ++m) ws_remove_member(ipc, ws, m);",
         "/* EndedWaitSetKeepsRefs */"),
    ]),
    ("WatchMissesWaitingCalls", "ipc", "kernel/qk-core/ipc.c", [
        ("already_happened = calls ? (ep->q_head != QK_NO_DOM) : ep->noticed_no_senders;",
         "already_happened = !calls && ep->noticed_no_senders;"),
    ]),
    ("FailKeepsInFlight", "ipc", "kernel/qk-core/ipc.c", [
        ("ipc->doms->domains[to].caps[m.gift_slot].in_flight = false;", "/* FailKeepsInFlight */"),
    ]),
    ("ResumeKeepsWaiter", "ipc", "kernel/qk-core/ipc.c", [
        ("ws->waiter = QK_NO_DOM;\n        if (ws_take", "if (ws_take"),
    ]),
    ("TimeoutKeepsWaiter", "ipc", "kernel/qk-core/ipc.c", [
        ("if (ws) ws->waiter = QK_NO_DOM;\n    ipc->thr[dom] = QK_THR_IDLE;", "(void)ws;\n    ipc->thr[dom] = QK_THR_IDLE;"),
    ]),
    ("GivenServerLosesWatch", "ipc", "kernel/qk-core/ipc.c", [
        ("ipc->doms->domains[idx].caps[m.gift_slot] = (QkCap){};",
         "ipc->doms->domains[idx].caps[m.gift_slot] = (QkCap){}; "
         "if (held.kind == QK_CAP_ENDPOINT_SERVER) { QkEndpointObj *g = ep_of(ipc, held.target); "
         "if (g) unwatch_ref(ipc, g->on_call); }"),
    ]),

    # Only a new occupant of the dead caller's slot shows this one.
    ("ReplyIgnoresGeneration", "ipc", "kernel/qk-core/ipc.c", [
        ("if (!dom_alive(ipc, to) || ipc->doms->domains[to].generation != m.gen) {\n"
         "        return QK_IPC_STALE;",
         "if (!dom_alive(ipc, to)) {\n"
         "        return QK_IPC_STALE;"),
    ]),

    # ---- lease.c (20) -------------------------------------------------------
    ("NoTlbWait", "lease", "kernel/qk-core/lease.c", [
        ("g->windows[w].state = QK_DEP_STOPPING;",
         "g->windows[w].state = QK_DEP_GONE;"),
    ]),
    ("NoDrainWait", "lease", "kernel/qk-core/lease.c", [
        ("(!hal || !hal->stream_drained || hal->stream_drained(hal->ctx, (uint8_t)s))",
         "true"),
    ]),
    ("MintWhileEnding", "lease", "kernel/qk-core/lease.c", [
        ("case QK_LS_CLEAR:\n    case QK_LS_ENDED:\n    case QK_LS_FREE:\n        return false;",
         "case QK_LS_CLEAR:\n    case QK_LS_ENDED:\n        return true;\n    case QK_LS_FREE:\n        return false;"),
    ]),
    ("NoCascade", "lease", "kernel/qk-core/lease.c", [
        ("if (g->leases[l].state == QK_LS_HELD) g->leases[l].state = QK_LS_QUIESCING;",
         "if (g->leases[l].state == QK_LS_HELD) g->leases[l].state = QK_LS_QUIESCING; return;"),
    ]),
    ("ClearBeforeChildren", "lease", "kernel/qk-core/lease.c", [
        ("if (!waiting && children_ended(g, l)) {\n        g->leases[l].state = (g->leases[l].provider != QK_DOM_NONE)",
         "if (!waiting) {\n        g->leases[l].state = (g->leases[l].provider != QK_DOM_NONE)"),
    ]),
    ("FreeWhileLent", "lease", "kernel/qk-core/lease.c", [
        ("if (g->mems[m].live && g->mems[m].holders == 0 && g->mems[m].lent == 0) {",
         "if (g->mems[m].live && g->mems[m].holders == 0) {"),
    ]),
    ("DeathKeepsDependents", "lease", "kernel/qk-core/lease.c", [
        ("(g->leases[l].state == QK_LS_HELD || g->leases[l].state == QK_LS_QUIESCING)) {",
         "false) {"),
    ]),
    ("ReleaseTrustsHolder", "lease", "kernel/qk-core/lease.c", [
        ("begin_quiesce(g, l);\n    g->leases[l].state = QK_LS_SEVERING;",
         "begin_quiesce(g, l);\n"
         "    for (size_t w = 0; w < QK_MAX_WINDOWS; ++w) { "
         "if (g->windows[w].lease == l && g->windows[w].state == QK_DEP_LIVE) g->windows[w].state = QK_DEP_GONE; }\n"
         "    g->leases[l].state = QK_LS_SEVERING;"),
    ]),
    ("NoDeadline", "lease", "kernel/qk-core/lease.c", [
        ("if (l >= QK_MAX_LEASES) return;",
         "(void)g; (void)l; return;"),
    ]),
    ("LendToDeadStream", "lease", "kernel/qk-core/lease.c", [
        ("if (s >= QK_MAX_STREAMS || m >= QK_MAX_MEMS) return QK_LE_DEAD;\n"
         "    if (g->streams[s].state != QK_DEP_LIVE) return QK_LE_DEAD;",
         "if (s >= QK_MAX_STREAMS || m >= QK_MAX_MEMS) return QK_LE_DEAD;\n"
         "    /* LendToDeadStream */"),
    ]),
    # The names AnyoneEnds, AnyoneReleases and AnyoneAcksClear are those of the sibling
    # Cortland (BSD-3-Clause, X.14).
    ("AnyoneEnds", "lease", "kernel/qk-core/lease.c", [
        ("if (g->leases[l].provider != by) return QK_LE_NOT_PROVIDER;\n    if (g->leases[l].state != QK_LS_HELD) return",
         "(void)by;\n    if (g->leases[l].state != QK_LS_HELD) return"),
    ]),
    ("AnyoneReleases", "lease", "kernel/qk-core/lease.c", [
        ("if (g->leases[l].holder != by) return QK_LE_NOT_PROVIDER;", "(void)by;"),
    ]),
    ("AnyoneAcksClear", "lease", "kernel/qk-core/lease.c", [
        ("if (g->leases[l].provider != by) return QK_LE_NOT_PROVIDER;\n    if (g->leases[l].state != QK_LS_CLEAR) return",
         "(void)by;\n    if (g->leases[l].state != QK_LS_CLEAR) return"),
    ]),
    ("ForcePeer", "lease", "kernel/qk-core/lease.c", [
        ("if (g->peers[p].state == QK_DEP_STOPPING &&\n"
         "            hal && hal->peer_stopped && hal->peer_stopped(hal->ctx, (uint8_t)p)) {",
         "if (g->peers[p].state == QK_DEP_STOPPING &&\n"
         "            ((hal && hal->peer_stopped && hal->peer_stopped(hal->ctx, (uint8_t)p)) || g->leases[l].forced)) {"),
    ]),
    ("WaitForUnconfined", "lease", "kernel/qk-core/lease.c", [
        ("if (g->unconfined[s]) {",
         "if (false) {"),
    ]),
    ("ParentIgnoresPin", "lease", "kernel/qk-core/lease.c", [
        ("g->leases[l].state = QK_LS_PINNED;",
         "g->leases[l].state = waiting ? QK_LS_PINNED : QK_LS_CLEAR;"),
    ]),
    ("SecondLendReplaces", "lease", "kernel/qk-core/lease.c", [
        ("mem->lent |= (1u << s);",
         "mem->lent = (1u << s);"),
    ]),
    ("CollectAllMembers", "lease", "kernel/qk-core/lease.c", [
        ("if (hal && hal->iommu_unmap) hal->iommu_unmap(hal->ctx, s, (uint8_t)m);\n            g->mems[m].lent &= ~(1u << s);",
         "if (hal && hal->iommu_unmap) hal->iommu_unmap(hal->ctx, s, (uint8_t)m);\n            g->mems[m].lent = 0;"),
    ]),
    ("FreeOnAnyDeath", "lease", "kernel/qk-core/lease.c", [
        ("g->mems[m].holders &= ~b;",
         "if ((g->mems[m].holders & b) != 0) g->mems[m].holders = 0;"),
    ]),
    ("ProviderBlocks", "lease", "kernel/qk-core/lease.c", [
        ("case QK_LS_CLEAR:\n        g->leases[l].state = QK_LS_ENDED;",
         "case QK_LS_CLEAR:\n        /* ProviderBlocks */"),
    ]),

    # ---- session.c (34) -----------------------------------------------------
    ("ReuseIds", "session", "lib/vcore/session.c", [
        ("    remove_object(s, idx);\n    return e;\n}",
         "    remove_object(s, idx);\n    s->next_id = id;\n    return e;\n}"),
    ]),
    ("DestroyedIsFatal", "session", "lib/vcore/session.c", [
        ("            if (deliver) {\n                s->announced = made;",
         "            if (!find_object(s, id, &idx)) return err_closed(session_close(s, VC_VIOL_ID));\n"
         "            if (deliver) {\n                s->announced = made;"),
    ]),
    ("NoGoneAnswer", "session", "lib/vcore/session.c", [
        ("            if (h.call != 0) {\n                e = vc_session_reply(",
         "            if (false) {\n                e = vc_session_reply("),
    ]),
    ("FailedAcceptsRequests", "session", "lib/vcore/session.c", [
        ("                if (s->objects[idx].has_failed) {\n                    status = failed_status",
         "                if (false) {\n                    status = failed_status"),
    ]),
    ("StateGrows", "session", "lib/vcore/session.c", [
        ("if (find_queued(s, VC_CLASS_STATE, object, opcode, key, &slot)) {",
         "if (false && find_queued(s, VC_CLASS_STATE, object, opcode, key, &slot)) {"),
        ("if (kind == VC_ENT_COALESCED && s->queued_coalesced >= s->limits.coalesced) {",
         "if (false) {"),
    ]),
    ("StateKeepsOld", "session", "lib/vcore/session.c", [
        ("        if (body_len > 0) memcpy(ent->bytes + VC_HEADER_BYTES, body, body_len);\n        ent->len = size;",
         "        ent->len = size;"),
    ]),
    ("NoReplySlots", "session", "lib/vcore/session.c", [
        ("    return enqueue2(s, VC_ENT_REPLY, VC_CLASS_RELIABLE, object, VC_OP_REPLY, 0, call,",
         "    if (s->owed > 0) --s->owed;\n"
         "    return enqueue2(s, VC_ENT_RELIABLE, VC_CLASS_RELIABLE, object, VC_OP_REPLY, 0, call,"),
    ]),
    ("NoReset", "session", "lib/vcore/session.c", [
        ("    s->reset_due = true;\n", ""),
    ]),
    ("IgnoreFailed", "session", "lib/vcore/session.c", [
        ("    if (s->objects[idx].has_failed) return err_failed(s->objects[idx].failed_reason);\n", ""),
    ]),
    ("DestroyBeforeRoom", "session", "lib/vcore/session.c", [
        ("    e = enqueue2(s, VC_ENT_LIFETIME, VC_CLASS_RELIABLE, id, VC_OP_DESTROY, 0, 0,",
         "    remove_object(s, idx);\n"
         "    e = enqueue2(s, VC_ENT_LIFETIME, VC_CLASS_RELIABLE, id, VC_OP_DESTROY, 0, 0,"),
        ("    if (e.kind != VC_OK) return e;\n    remove_object(s, idx);\n    return e;",
         "    return e;"),
    ]),
    ("RefusedCallIsPending", "session", "lib/vcore/session.c", [
        ("    if (e.kind != VC_OK) return e;\n    ++s->next_call;",
         "    ++s->next_call;"),
    ]),
    ("ReplyNeverRepaid", "session", "lib/vcore/session.c", [
        ("            if (s->owed > 0) --s->owed;\n            break;",
         "            break;"),
    ]),
    ("AccumulateReplaces", "session", "lib/vcore/session.c", [
        ("        combine(ent->bytes + VC_HEADER_BYTES, body, body_len);",
         "        memcpy(ent->bytes + VC_HEADER_BYTES, body, body_len);\n        (void)combine;"),
    ]),
    ("FullClientDropsSilently", "session", "lib/vcore/session.c", [
        ("    if (s->side == VC_SIDE_CLIENT) return err_simple(VC_ERR_WOULD_BLOCK);",
         "    if (s->side == VC_SIDE_CLIENT) return err_ok();"),
    ]),
    # The client's own messages to an object, which only the search's sends can tell apart.
    ("SendsOvertake", "session", "lib/vcore/session.c", [
        ("    s->order_ring[tail] = slot;\n    ++s->order_len;",
         "    s->order_ring[tail] = slot;\n"
         "    if (s->order_len > 0 && s->side == VC_SIDE_CLIENT) {\n"
         "        size_t before = (tail + s->total_slots - 1) % s->total_slots;\n"
         "        uint16_t other = s->order_ring[before];\n"
         "        if (s->slots[slot].bytes[0] != 0 && s->slots[other].opcode == s->slots[slot].opcode) {\n"
         "            s->order_ring[before] = slot;\n"
         "            s->order_ring[tail] = other;\n"
         "        }\n"
         "    }\n"
         "    ++s->order_len;"),
    ]),
    ("DestroyKeepsObject", "session", "lib/vcore/session.c", [
        ("                remove_object(s, idx);\n                break;\n            }\n            continue;",
         "                break;\n            }\n            continue;"),
    ]),
    ("GoneSaysOk", "session", "lib/vcore/session.c", [
        ("            uint16_t status = VC_STATUS_GONE;",
         "            uint16_t status = VC_STATUS_OK;"),
    ]),
    ("EventsOvertake", "session", "lib/vcore/session.c", [
        ("    s->order_ring[tail] = slot;\n    ++s->order_len;",
         "    s->order_ring[tail] = slot;\n"
         "    if (s->order_len > 0 && s->side == VC_SIDE_SERVICE) {\n"
         "        size_t before = (tail + s->total_slots - 1) % s->total_slots;\n"
         "        uint16_t other = s->order_ring[before];\n"
         "        if (s->slots[slot].bytes[0] != 0 && s->slots[other].opcode == s->slots[slot].opcode) {\n"
         "            s->order_ring[before] = slot;\n"
         "            s->order_ring[tail] = other;\n"
         "        }\n"
         "    }\n"
         "    ++s->order_len;"),
    ]),
    ("SendDroppedWhenFull", "session", "lib/vcore/session.c", [
        ("VcErr e = session_usable(s, object);\n    if (e.kind != VC_OK) return e;\n"
         "    return enqueue2(s, VC_ENT_RELIABLE,",
         "VcErr e = session_usable(s, object);\n    if (e.kind != VC_OK) return e;\n"
         "    if (s->side == VC_SIDE_CLIENT && s->queued_reliable >= s->limits.reliable) return err_ok();\n"
         "    return enqueue2(s, VC_ENT_RELIABLE,"),
    ]),
    ("DestroyedStillHears", "session", "lib/vcore/session.c", [
        ("            if (deliver) {\n                s->announced = made;",
         "            if (!deliver && s->side == VC_SIDE_CLIENT && !find_object(s, id, &idx)) break;\n"
         "            if (deliver) {\n                s->announced = made;"),
    ]),
    ("FailureUnsent", "session", "lib/vcore/session.c", [
        ("    e = notify_failed(s, VC_ENT_RELIABLE, id, reason);\n    if (e.kind != VC_OK) return e;",
         "    if (e.kind != VC_OK) return e;"),
    ]),
    # What makes or ends an object, as a service queues it (V-38).
    ("OverflowDropsLifetime", "session", "lib/vcore/session.c", [
        ("        if (s->slots[idx].kind == VC_ENT_RELIABLE) {",
         "        if (s->slots[idx].kind == VC_ENT_RELIABLE || s->slots[idx].kind == VC_ENT_LIFETIME) {"),
    ]),
    ("LifetimeOverflows", "session", "lib/vcore/session.c", [
        ("    if (kind == VC_ENT_LIFETIME && s->queued_reliable >= s->limits.reliable) {\n"
         "        return err_simple(VC_ERR_WOULD_BLOCK);",
         "    if (kind == VC_ENT_LIFETIME && s->queued_reliable >= s->limits.reliable) {\n"
         "        return session_overflow(s);"),
    ]),
    ("LifetimeSkipsLimit", "session", "lib/vcore/session.c", [
        ("    if (kind == VC_ENT_LIFETIME && s->queued_reliable >= s->limits.reliable) {",
         "    if (kind == VC_ENT_LIFETIME && s->side == VC_SIDE_CLIENT && s->queued_reliable >= s->limits.reliable) {"),
    ]),
    # Two objects' State meet only where there are two objects.
    ("CoalesceAcrossObjects", "session", "lib/vcore/session.c", [
        ("e->cls == cls && e->object == object && e->opcode",
         "e->cls == cls && (e->object == object || object != 0) && e->opcode"),
    ]),
    # Only a service that refuses for quota shows this one.
    ("QuotaForgetsId", "session", "lib/vcore/session.c", [
        ("    s->announced = 0;\n    return insert_object(s, id);",
         "    s->announced = 0;\n    e = insert_object(s, id);\n    if (e.kind != VC_OK) s->peer_high = id - 2;\n    return e;"),
    ]),
    # The creation mark (V-39), and the refusal and its reason (V-40).
    ("DiscardForgetsId", "session", "lib/vcore/session.c", [
        ("            if (h.creates) s->peer_high = made;", "            if (false) s->peer_high = made;"),
        ("            if (deliver) {\n                s->announced = made;",
         "            if (deliver) {\n                if (h.creates) s->peer_high = made;\n                s->announced = made;"),
    ]),
    ("MarkNeverSet", "session", "lib/vcore/session.c", [
        ("    s->slots[s->order_ring[(s->order_head + s->order_len - 1) % s->total_slots]].bytes[22] |= VC_WIRE_CREATES;\n", ""),
    ]),
    ("OrphanNeverTold", "session", "lib/vcore/session.c", [
        ("                    if (h.creates) {\n                        s->refusal_id = made;",
         "                    if (false) {\n                        s->refusal_id = made;"),
    ]),
    ("GoneNotSwapped", "session", "lib/vcore/session.c", [
        ("if (status == VC_STATUS_GONE && find_object(s, h.object, &idx) && s->objects[idx].has_failed) {",
         "if (false && find_object(s, h.object, &idx)) {"),
    ]),
    ("RefusalDroppable", "session", "lib/vcore/session.c", [
        ("    if (notify_failed(s, VC_ENT_LIFETIME, s->refusal_id, s->refusal_reason).kind == VC_OK) s->refusal_id = 0;",
         "    if (notify_failed(s, VC_ENT_RELIABLE, s->refusal_id, s->refusal_reason).kind == VC_OK) s->refusal_id = 0;"),
    ]),
    ("ReadsPastRefusal", "session", "lib/vcore/session.c", [
        ("        if (s->refusal_id != 0) return err_ok();\n", ""),
    ]),
    ("HeldRefusalOutlivesOverflow", "session", "lib/vcore/session.c", [
        ("    // Dropping makes room as sending does, and nothing else may come along to send.\n    send_refusal(s);\n", ""),
    ]),
    ("HeldRefusalForgotten", "session", "lib/vcore/session.c", [
        ("        s->free_stack[s->free_len++] = slot;\n        send_refusal(s);",
         "        s->free_stack[s->free_len++] = slot;\n        s->refusal_id = 0;"),
    ]),
]


def compile_obj(src: Path, obj: Path, inc: Path) -> subprocess.CompletedProcess:
    return subprocess.run(
        [*CC, *CFLAGS, "-I", str(inc), "-c", str(src), "-o", str(obj)],
        capture_output=True,
        text=True,
    )


def link_and_run(suite: str, objs: list[Path], exe: Path) -> tuple[str, str]:
    """Returns (outcome, detail). PASS is a clean exit and VIOLATION is the suite
    reporting a broken invariant. Every other outcome is a failure of the check."""
    link = subprocess.run([*CC, *CFLAGS, *(str(o) for o in objs), *LDFLAGS, "-o", str(exe)],
                          capture_output=True, text=True)
    if link.returncode != 0:
        return ("LINK-ERROR", link.stderr.strip())
    try:
        run = subprocess.run([str(exe)], capture_output=True, text=True, errors="replace", timeout=TIMEOUT_S)
    except subprocess.TimeoutExpired:
        return ("TIMEOUT", f"still running after {TIMEOUT_S} s")
    err = run.stderr.strip()
    if run.returncode == 0:
        return ("PASS", "")
    if run.returncode < 0:
        return ("CRASH", f"signal {-run.returncode}: {err[-500:]}")
    report = next((l for l in err.splitlines() if l.startswith(f"{suite} checker FAIL")), None)
    if run.returncode != 1 or report is None:
        return ("ERROR", f"exit {run.returncode} without a violation report: {err[-500:]}")
    if "INCOMPLETE" in report:
        return ("INCOMPLETE", report)
    if suite in SEARCHED and not report.startswith(f"{suite} checker FAIL in the search"):
        return ("NOT-BY-THE-SEARCH", report)
    return ("VIOLATION", report)


def run_flaw(idx: int, flaw, work: Path, base_objs: dict[str, Path], orig_texts: dict[str, str]):
    name, suite, rel_src, edits = flaw
    text = orig_texts[rel_src]
    for old, new in edits:
        count = text.count(old)
        if count != 1:
            return (suite, name, f"PATCH-ERROR (matched {count} times)")
        text = text.replace(old, new, 1)

    case_dir = work / f"case_{idx:02d}_{suite}_{name}"
    case_dir.mkdir()
    mut_src = case_dir / Path(rel_src).name
    mut_src.write_text(text)
    mut_obj = case_dir / "mut.o"
    # A mutated copy finds its headers where the original lives.
    r = compile_obj(mut_src, mut_obj, work / "src" / Path(rel_src).parent)
    if r.returncode != 0:
        return (suite, name, f"BUILD-ERROR: {r.stderr.strip().splitlines()[-1] if r.stderr.strip() else 'failed'}")

    objs = [mut_obj if src == rel_src else base_objs[src] for src in SUITES[suite]]
    outcome, detail = link_and_run(suite, objs, case_dir / f"test_{suite}")
    if outcome == "VIOLATION":
        return (suite, name, "CAUGHT")
    if outcome == "PASS":
        return (suite, name, "MISSED")
    return (suite, name, f"{outcome}: {detail}")


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="valance-flaws-") as tmp:
        work = Path(tmp)
        src_root = work / "src"
        shutil.copytree(ROOT / "kernel" / "qk-core", src_root / "kernel" / "qk-core")
        shutil.copytree(ROOT / "lib" / "vcore", src_root / "lib" / "vcore")
        (src_root / "runtime" / "bootimage").mkdir(parents=True)
        shutil.copy2(ROOT / "runtime" / "bootimage" / "bootimage.h",
                     src_root / "runtime" / "bootimage" / "bootimage.h")

        base_objs: dict[str, Path] = {}
        for name in sorted({src for srcs in SUITES.values() for src in srcs}):
            src = src_root / name
            obj = work / f"base_{src.stem}.o"
            r = compile_obj(src, obj, src.parent)
            if r.returncode != 0:
                print(f"check_flaws: failed to compile {name}:\n{r.stderr}", file=sys.stderr)
                return 1
            base_objs[name] = obj

        # A suite that fails unmutated would report every one of its flaws as caught.
        for suite, srcs in SUITES.items():
            outcome, detail = link_and_run(suite, [base_objs[s] for s in srcs], work / f"base_test_{suite}")
            if outcome != "PASS":
                print(f"check_flaws: the unmutated {suite} suite failed ({outcome}):\n{detail}", file=sys.stderr)
                return 1

        orig_texts = {
            rel: (src_root / rel).read_text()
            for rel in {f[2] for f in FLAWS}
        }

        with concurrent.futures.ThreadPoolExecutor() as pool:
            futs = [
                pool.submit(run_flaw, i, f, work, base_objs, orig_texts)
                for i, f in enumerate(FLAWS)
            ]
            results = [fut.result() for fut in futs]

    counts = {suite: [0, 0] for suite in SUITES}
    failures = []
    for suite, name, status in results:
        counts[suite][1] += 1
        if status == "CAUGHT":
            counts[suite][0] += 1
        else:
            failures.append((suite, name, status))

    for suite, (caught, total) in counts.items():
        print(f"flaw check ({suite}): {caught} of {total} seeded flaws caught")

    if failures:
        for suite, name, status in failures:
            print(f"FAIL [{suite}] {name}: {status}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
