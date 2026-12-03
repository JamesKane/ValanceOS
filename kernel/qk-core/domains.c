// SPDX-License-Identifier: BSD-2-Clause
// Domains, hierarchical budgets, generational capabilities, pins, and bounded teardown.
// Freestanding C23 (port of experiments/lease/src/domains.rs).
#include "qk_core.h"

#ifdef QK_CHECK_FLAWS
#define DFLAW(t, f) ((t)->flaw == (f))
#else
#define DFLAW(t, f) (false)
#endif

void qk_domains_init(QkDomainTable *t, size_t max_domains, size_t max_pins, uint32_t root_budget) {
    if (max_domains > QK_MAX_DOMAINS) max_domains = QK_MAX_DOMAINS;
    if (max_pins > QK_MAX_PINS) max_pins = QK_MAX_PINS;
    *t = (QkDomainTable){ .cap_domains = max_domains, .cap_pins = max_pins };
    if (max_domains > 0) {
        t->domains[QK_ROOT_DOMAIN] = (QkDomain){
            .life = QK_LIFE_ALIVE,
            .parent = QK_ROOT_DOMAIN,
            .generation = 1,
            .budget = root_budget,
        };
    }
}

static bool can_make(const QkDomainTable *t, uint16_t d) {
    if (d >= t->cap_domains) return false;
    if (DFLAW(t, QK_DFLAW_CREATE_WHILE_DYING)) {
        return t->domains[d].life != QK_LIFE_FREE;
    }
    uint16_t at = d;
    for (size_t hops = 0; hops <= t->cap_domains; ++hops) {
        const QkDomain *x = &t->domains[at];
        if (x->life != QK_LIFE_ALIVE) return false;
        if (at == QK_ROOT_DOMAIN) return true;
        at = x->parent;
    }
    return false;
}

enum QkDomErr qk_domains_create(QkDomainTable *t, uint16_t parent, uint32_t grant, QkHandle *out_cap) {
    if (!can_make(t, parent)) return QK_DOM_DEAD;
    if (t->domains[parent].budget < grant) return QK_DOM_BUDGET;
    size_t slot = t->cap_domains;
    for (size_t s = 0; s < t->cap_domains; ++s) {
        if (t->domains[s].life != QK_LIFE_FREE) continue;
        // A slot whose generation has run out is retired: one more and an old handle
        // would name the new occupant.
        if (t->domains[s].generation == QK_GEN_LAST && !DFLAW(t, QK_DFLAW_GENERATION_WRAPS)) continue;
        slot = s;
        break;
    }
    if (slot == t->cap_domains) return QK_DOM_EXHAUSTED;
    if (!DFLAW(t, QK_DFLAW_FREE_CHILD)) {
        t->domains[parent].budget -= grant;
    }
    uint32_t gen = t->domains[slot].generation + 1u;
    t->domains[slot] = (QkDomain){
        .life = QK_LIFE_ALIVE,
        .parent = parent,
        .generation = gen,
        .budget = grant,
    };
    if (out_cap) *out_cap = (QkHandle){ .index = (uint16_t)slot, .gen = gen };
    return QK_DOM_OK;
}

enum QkDomErr qk_domains_alloc(QkDomainTable *t, uint16_t d) {
    if (!can_make(t, d)) return QK_DOM_DEAD;
    if (t->domains[d].budget == 0) return QK_DOM_BUDGET;
    --t->domains[d].budget;
    ++t->domains[d].objects;
    return QK_DOM_OK;
}

enum QkDomErr qk_domains_free(QkDomainTable *t, uint16_t d) {
    if (d >= t->cap_domains || t->domains[d].life != QK_LIFE_ALIVE) return QK_DOM_DEAD;
    if (t->domains[d].objects == 0) return QK_DOM_NOTHING;
    --t->domains[d].objects;
    ++t->domains[d].budget;
    return QK_DOM_OK;
}

enum QkDomErr qk_domains_pin(QkDomainTable *t, uint16_t d, size_t pin) {
    if (pin >= t->cap_pins || t->pins[pin].active) return QK_DOM_EXHAUSTED;
    if (d >= t->cap_domains || t->domains[d].life != QK_LIFE_ALIVE) return QK_DOM_DEAD;
    if (t->domains[d].objects == 0) return QK_DOM_NOTHING;
    --t->domains[d].objects;
    t->pins[pin] = (QkPin){ .active = true, .owner = d };
    return QK_DOM_OK;
}

enum QkDomErr qk_domains_unpin(QkDomainTable *t, size_t pin) {
    if (pin >= t->cap_pins || !t->pins[pin].active) return QK_DOM_NOTHING;
    uint16_t owner = t->pins[pin].owner;
    ++t->domains[owner].budget;
    if (!DFLAW(t, QK_DFLAW_UNPIN_KEEPS_CHARGE)) {
        t->pins[pin].active = false;
    }
    return QK_DOM_OK;
}

enum QkDomErr qk_domains_kill(QkDomainTable *t, QkHandle cap, uint16_t by) {
    if (cap.index >= t->cap_domains) return QK_DOM_STALE;
    QkDomain *x = &t->domains[cap.index];
    if (x->life == QK_LIFE_FREE) return QK_DOM_STALE;
    if (x->generation != cap.gen && !DFLAW(t, QK_DFLAW_NO_GENERATION)) return QK_DOM_STALE;
    if (x->parent != by && !DFLAW(t, QK_DFLAW_ANYONE_KILLS)) return QK_DOM_NOT_PARENT;
    if (cap.index == QK_ROOT_DOMAIN) return QK_DOM_NOT_PARENT;
    x->life = QK_LIFE_DYING;
    return QK_DOM_OK;
}

static void finish_domain(QkDomainTable *t, uint16_t d) {
    uint16_t parent = t->domains[d].parent;
    for (size_t p = 0; p < t->cap_pins; ++p) {
        if (!t->pins[p].active || t->pins[p].owner != d) continue;
        if (DFLAW(t, QK_DFLAW_REFUND_PIN_AT_DEATH)) {
            ++t->domains[parent].budget;
            t->pins[p].owner = parent;
        } else if (DFLAW(t, QK_DFLAW_CHARGE_DIES_WITH_DOMAIN)) {
            t->pins[p].active = false;
        } else {
            t->pins[p].owner = parent;
        }
    }
    t->domains[parent].budget += t->domains[d].budget;
    uint32_t gen = t->domains[d].generation;
    t->domains[d] = (QkDomain){ .life = QK_LIFE_FREE, .parent = QK_ROOT_DOMAIN, .generation = gen };
}

bool qk_domains_advance(QkDomainTable *t, uint16_t *out_finished) {
    if (out_finished) *out_finished = UINT16_MAX;
    for (size_t d = 0; d < t->cap_domains; ++d) {
        if (t->domains[d].life != QK_LIFE_DYING) continue;
        bool waiting = false;
        for (size_t c = 0; c < t->cap_domains; ++c) {
            if (c == d || t->domains[c].life == QK_LIFE_FREE || t->domains[c].parent != (uint16_t)d) continue;
            if (DFLAW(t, QK_DFLAW_KILL_SKIPS_CHILDREN)) {
                t->domains[c].parent = t->domains[d].parent;
                continue;
            }
            waiting = true;
            if (t->domains[c].life == QK_LIFE_ALIVE) {
                t->domains[c].life = QK_LIFE_DYING;
                return true;
            }
        }
        if (waiting) continue;
        if (t->domains[d].objects > 0) {
            --t->domains[d].objects;
            ++t->domains[d].budget;
            return true;
        }
        finish_domain(t, (uint16_t)d);
        if (out_finished) *out_finished = (uint16_t)d;
        return true;
    }
    return false;
}

bool qk_domain_grant(QkDomainTable *t, uint16_t d, uint32_t slot, QkCap cap) {
    if (d >= t->cap_domains || slot >= QK_MAX_SLOTS) return false;
    if (t->domains[d].life != QK_LIFE_ALIVE) return false;
    if (t->domains[d].caps[slot].kind != QK_CAP_NONE) return false;
    t->domains[d].caps[slot] = cap;
    return true;
}

bool qk_domain_alloc_slot(const QkDomainTable *t, uint16_t d, uint32_t *out_slot) {
    if (d >= t->cap_domains || t->domains[d].life != QK_LIFE_ALIVE) return false;
    const QkDomain *dom = &t->domains[d];
    size_t free_cnt = 0;
    size_t first = QK_MAX_SLOTS;
    for (size_t s = 1; s < QK_MAX_SLOTS; ++s) {
        if (dom->caps[s].kind == QK_CAP_NONE) {
            ++free_cnt;
            if (first == QK_MAX_SLOTS) first = s;
        }
    }
    if (free_cnt <= dom->reserved_slots || first == QK_MAX_SLOTS) return false;
    if (out_slot) *out_slot = (uint32_t)first;
    return true;
}

enum QkDomErr qk_domain_close_cap(QkDomainTable *t, uint16_t d, uint32_t slot, QkCap *out_old) {
    if (d >= t->cap_domains || t->domains[d].life != QK_LIFE_ALIVE) return QK_DOM_DEAD;
    if (slot >= QK_MAX_SLOTS) return QK_DOM_NOTHING;
    QkCap *c = &t->domains[d].caps[slot];
    if (c->kind == QK_CAP_NONE) return QK_DOM_NOTHING;
    if (c->in_flight) return QK_DOM_BUDGET; // busy
    if (out_old) *out_old = *c;
    *c = (QkCap){};
    return QK_DOM_OK;
}
