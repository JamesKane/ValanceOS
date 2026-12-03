// SPDX-License-Identifier: BSD-2-Clause
// Exhaustive state-space checker for kernel/qk-core/domains.c with seeded flaws.
// Compile with -DQK_CHECK_FLAWS.
#include "qk_core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static constexpr size_t NDOM = 4;
static constexpr size_t NPIN = 2;
static constexpr uint32_t TOTAL_BUDGET = 4;
static constexpr size_t MAX_STATES = 400'000;
static constexpr size_t HT_CAP = 1 << 20; // 1M buckets

typedef struct {
    uint8_t life[NDOM];
    uint8_t parent[NDOM];
    uint8_t budget[NDOM];
    uint8_t objects[NDOM];
    uint8_t pin_owner[NPIN]; // 0xff = inactive
} State;

static uint64_t hash_state(const State *s) {
    uint64_t h = 0xcbf29ce484222325ULL;
    const uint8_t *p = (const uint8_t *)s;
    for (size_t i = 0; i < sizeof(*s); ++i) {
        h = (h ^ p[i]) * 0x100000001b3ULL;
    }
    return h ? h : 1;
}

static State pack_state(const QkDomainTable *t) {
    State s = {};
    for (size_t i = 0; i < NDOM; ++i) {
        s.life[i] = (uint8_t)t->domains[i].life;
        s.parent[i] = (uint8_t)t->domains[i].parent;
        s.budget[i] = (uint8_t)t->domains[i].budget;
        s.objects[i] = (uint8_t)t->domains[i].objects;
    }
    for (size_t i = 0; i < NPIN; ++i) {
        s.pin_owner[i] = t->pins[i].active ? (uint8_t)t->pins[i].owner : 0xffu;
    }
    return s;
}

static void unpack_state(const State *s, enum QkDomFlaw flaw, QkDomainTable *t) {
    qk_domains_init(t, NDOM, NPIN, 0);
    t->flaw = flaw;
    for (size_t i = 0; i < NDOM; ++i) {
        t->domains[i].life = (enum QkLife)s->life[i];
        t->domains[i].parent = s->parent[i];
        t->domains[i].generation = 1;
        t->domains[i].budget = s->budget[i];
        t->domains[i].objects = s->objects[i];
    }
    for (size_t i = 0; i < NPIN; ++i) {
        if (s->pin_owner[i] != 0xffu) {
            t->pins[i] = (QkPin){ .active = true, .owner = s->pin_owner[i] };
        }
    }
}

static const char *check_invariants(const QkDomainTable *t) {
    // 1. Conservation of budget: sum(budget + objects) + active_pins == TOTAL_BUDGET
    uint32_t sum = 0;
    for (size_t i = 0; i < NDOM; ++i) {
        if (t->domains[i].life == QK_LIFE_FREE) {
            if (t->domains[i].budget != 0 || t->domains[i].objects != 0) return "free domain holds resources";
            continue;
        }
        sum += t->domains[i].budget + t->domains[i].objects;
    }
    for (size_t p = 0; p < NPIN; ++p) {
        if (t->pins[p].active) {
            ++sum;
            uint16_t o = t->pins[p].owner;
            if (o >= NDOM || t->domains[o].life == QK_LIFE_FREE) return "pin owned by free domain";
        }
    }
    if (sum != TOTAL_BUDGET) return "budget conservation violated";
    // 2. Root is always alive
    if (t->domains[QK_ROOT_DOMAIN].life != QK_LIFE_ALIVE) return "root died";
    // 3. No live child of a free domain
    for (size_t i = 1; i < NDOM; ++i) {
        if (t->domains[i].life != QK_LIFE_FREE) {
            uint16_t p = t->domains[i].parent;
            if (t->domains[p].life == QK_LIFE_FREE) return "orphan live domain";
        }
    }
    return nullptr;
}

typedef struct {
    State *states;
    size_t count;
    size_t *ht; // 1-based index into states, 0 = empty
} Seen;

static bool seen_insert(Seen *sn, const State *s) {
    uint64_t h = hash_state(s);
    size_t mask = HT_CAP - 1;
    size_t idx = (size_t)h & mask;
    while (sn->ht[idx] != 0) {
        if (memcmp(&sn->states[sn->ht[idx] - 1], s, sizeof(*s)) == 0) return false;
        idx = (idx + 1) & mask;
    }
    if (sn->count >= MAX_STATES) return false;
    sn->states[sn->count] = *s;
    sn->ht[idx] = sn->count + 1;
    ++sn->count;
    return true;
}

static bool run_checker(enum QkDomFlaw flaw, const char **out_err, size_t *out_states) {
    Seen sn = {
        .states = malloc(MAX_STATES * sizeof(State)),
        .ht = calloc(HT_CAP, sizeof(size_t)),
    };
    QkDomainTable init = {};
    qk_domains_init(&init, NDOM, NPIN, TOTAL_BUDGET);
    init.flaw = flaw;
    State s0 = pack_state(&init);
    seen_insert(&sn, &s0);

    const char *viol = nullptr;
    for (size_t qi = 0; qi < sn.count && !viol; ++qi) {
        State cur = sn.states[qi];
        QkDomainTable base = {};
        unpack_state(&cur, flaw, &base);
        viol = check_invariants(&base);
        if (viol) break;

        // 1. Create child from any domain with grant 0..2
        for (uint16_t p = 0; p < NDOM && !viol; ++p) {
            for (uint32_t g = 0; g <= 2 && !viol; ++g) {
                QkDomainTable nxt = base;
                QkHandle cap = {};
                if (qk_domains_create(&nxt, p, g, &cap) == QK_DOM_OK) {
                    // Check: did a dying ancestor allow creation?
                    uint16_t a = p;
                    for (size_t h = 0; h < NDOM; ++h) {
                        if (base.domains[a].life != QK_LIFE_ALIVE) {
                            viol = "created under dying ancestor";
                            break;
                        }
                        if (a == QK_ROOT_DOMAIN) break;
                        a = base.domains[a].parent;
                    }
                    if (!viol) {
                        State ns = pack_state(&nxt);
                        seen_insert(&sn, &ns);
                    }
                }
            }
        }
        // 2. Alloc / free object
        for (uint16_t d = 0; d < NDOM && !viol; ++d) {
            QkDomainTable nxt = base;
            if (qk_domains_alloc(&nxt, d) == QK_DOM_OK) {
                uint16_t a = d;
                for (size_t h = 0; h < NDOM; ++h) {
                    if (base.domains[a].life != QK_LIFE_ALIVE) {
                        viol = "alloc under dying ancestor";
                        break;
                    }
                    if (a == QK_ROOT_DOMAIN) break;
                    a = base.domains[a].parent;
                }
                if (!viol) {
                    State ns = pack_state(&nxt);
                    seen_insert(&sn, &ns);
                }
            }
            nxt = base;
            if (qk_domains_free(&nxt, d) == QK_DOM_OK) {
                State ns = pack_state(&nxt);
                seen_insert(&sn, &ns);
            }
        }
        // 3. Pin / unpin
        for (uint16_t d = 0; d < NDOM && !viol; ++d) {
            for (size_t p = 0; p < NPIN && !viol; ++p) {
                QkDomainTable nxt = base;
                if (qk_domains_pin(&nxt, d, p) == QK_DOM_OK) {
                    State ns = pack_state(&nxt);
                    seen_insert(&sn, &ns);
                }
            }
        }
        for (size_t p = 0; p < NPIN && !viol; ++p) {
            QkDomainTable nxt = base;
            if (qk_domains_unpin(&nxt, p) == QK_DOM_OK) {
                State ns = pack_state(&nxt);
                seen_insert(&sn, &ns);
            }
        }
        // 4. Kill (including stale generation & non-parent attempts!)
        for (uint16_t target = 1; target < NDOM && !viol; ++target) {
            for (uint16_t by = 0; by < NDOM && !viol; ++by) {
                if (base.domains[target].life != QK_LIFE_FREE) {
                    QkDomainTable nxt = base;
                    QkHandle cap = { target, base.domains[target].generation };
                    if (qk_domains_kill(&nxt, cap, by) == QK_DOM_OK) {
                        if (base.domains[target].parent != by) {
                            viol = "non-parent killed domain";
                            break;
                        }
                        State ns = pack_state(&nxt);
                        seen_insert(&sn, &ns);
                    }
                    nxt = base;
                    QkHandle stale = { target, base.domains[target].generation + 1u };
                    if (qk_domains_kill(&nxt, stale, by) == QK_DOM_OK) {
                        viol = "stale generation killed domain";
                        break;
                    }
                }
            }
        }
        // 5. Advance teardown
        {
            QkDomainTable nxt = base;
            uint16_t fin = UINT16_MAX;
            if (qk_domains_advance(&nxt, &fin)) {
                for (size_t c = 1; c < NDOM; ++c) {
                    if (base.domains[c].life != QK_LIFE_FREE &&
                        nxt.domains[c].life != QK_LIFE_FREE &&
                        base.domains[c].parent != nxt.domains[c].parent) {
                        viol = "child reparented instead of killed";
                        break;
                    }
                }
                if (!viol) {
                    State ns = pack_state(&nxt);
                    seen_insert(&sn, &ns);
                }
            }
        }
    }

    bool incomplete = (!viol && sn.count >= MAX_STATES);
    *out_states = sn.count;
    *out_err = incomplete ? "INCOMPLETE" : viol;
    free(sn.states);
    free(sn.ht);
    return viol == nullptr && !incomplete;
}

// The state space leaves generations out, so their end is checked here: a slot at
// its last generation must not be given a new occupant under an old one's number.
static bool generations_end(enum QkDomFlaw flaw) {
    QkDomainTable t = {};
    qk_domains_init(&t, 2, 0, 4);
    t.flaw = flaw;
    t.domains[1].generation = QK_GEN_LAST;
    QkHandle h = {};
    return qk_domains_create(&t, 0, 1, &h) == QK_DOM_EXHAUSTED;
}

static bool run_checker_all(enum QkDomFlaw flaw, const char **out_err, size_t *out_states);

int main(void) {
    const char *err = nullptr;
    size_t states = 0;
    if (!run_checker_all(QK_DFLAW_NONE, &err, &states)) {
        fprintf(stderr, "domains checker FAIL on clean model: %s (%zu states)\n", err, states);
        return 1;
    }
    printf("domains checker: clean model holds (%zu states)\n", states);

    static const struct {
        enum QkDomFlaw f;
        const char *name;
    } FLAWS[] = {
        { QK_DFLAW_FREE_CHILD, "FreeChild" },
        { QK_DFLAW_KILL_SKIPS_CHILDREN, "KillSkipsChildren" },
        { QK_DFLAW_REFUND_PIN_AT_DEATH, "RefundPinAtDeath" },
        { QK_DFLAW_CHARGE_DIES_WITH_DOMAIN, "ChargeDiesWithDomain" },
        { QK_DFLAW_CREATE_WHILE_DYING, "CreateWhileDying" },
        { QK_DFLAW_NO_GENERATION, "NoGeneration" },
        { QK_DFLAW_UNPIN_KEEPS_CHARGE, "UnpinKeepsCharge" },
        { QK_DFLAW_ANYONE_KILLS, "AnyoneKills" },
        { QK_DFLAW_GENERATION_WRAPS, "GenerationWraps" },
    };
    for (size_t i = 0; i < sizeof(FLAWS) / sizeof(FLAWS[0]); ++i) {
        if (run_checker_all(FLAWS[i].f, &err, &states)) {
            fprintf(stderr, "domains checker FAIL: missed seeded flaw %s!\n", FLAWS[i].name);
            return 1;
        }
    }
    printf("domains checker: all 9 of 9 seeded flaws caught\n");
    return 0;
}

static bool run_checker_all(enum QkDomFlaw flaw, const char **out_err, size_t *out_states) {
    if (!generations_end(flaw)) {
        *out_err = "a retired slot was reused";
        *out_states = 0;
        return false;
    }
    return run_checker(flaw, out_err, out_states);
}
