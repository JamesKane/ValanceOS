// SPDX-License-Identifier: BSD-2-Clause
// Second-line validation of generated manifests. Freestanding C23.
#include "manifest.h"

static constexpr uint64_t MAN_PAGE = 4096;

static ManBad ok(void) { return (ManBad){ .kind = MAN_OK }; }
static ManBad bad_idx(enum ManBadKind k, size_t idx) { return (ManBad){ .kind = k, .index = idx }; }
static ManBad bad_dangling(const char *tag, size_t idx) { return (ManBad){ .kind = MAN_BAD_DANGLING, .tag = tag, .index = idx }; }
static ManBad bad_pair(enum ManBadKind k, size_t a, size_t b) { return (ManBad){ .kind = k, .index = a, .other = b }; }
static ManBad bad_id(enum ManBadKind k, uint32_t id) { return (ManBad){ .kind = k, .id = id }; }

static ManBad check_domains(const Manifest *m) {
    if (m->domains_len == 0 || m->domains[0].parent != MAN_NONE) {
        return (ManBad){ .kind = MAN_BAD_NO_ROOT };
    }
    for (size_t i = 1; i < m->domains_len; ++i) {
        uint16_t p = m->domains[i].parent;
        if (p == MAN_NONE) return bad_idx(MAN_BAD_TWO_ROOTS, i);
        if ((size_t)p >= i) return bad_idx(MAN_BAD_PARENT_AFTER_CHILD, i);
        size_t at = p;
        size_t depth = 1;
        while (m->domains[at].parent != MAN_NONE) {
            at = m->domains[at].parent;
            ++depth;
        }
        if (depth > MAN_MAX_DEPTH) return bad_idx(MAN_BAD_TOO_DEEP, i);
    }
    return ok();
}

static ManBad supply_depth(const Manifest *m, size_t i, size_t steps, size_t *out) {
    if (steps > m->supplies_len) return bad_idx(MAN_BAD_SUPPLY_CYCLE, i);
    const ManSupply *x = &m->supplies[i];
    if (x->by == MAN_NONE) {
        *out = 1;
        return ok();
    }
    size_t deepest = 0;
    for (size_t j = 0; j < x->under_len; ++j) {
        size_t d = 0;
        ManBad err = supply_depth(m, x->under[j], steps + 1, &d);
        if (err.kind != MAN_OK) return err;
        if (d > deepest) deepest = d;
    }
    for (size_t j = 0; j < x->through_len; ++j) {
        size_t ti = x->through[j];
        const ManInstance *inst = &m->instances[ti];
        for (size_t k = 0; k < inst->needs_len; ++k) {
            if ((size_t)inst->needs[k] >= m->supplies_len) {
                return bad_dangling("instance needs", ti);
            }
            size_t d = 0;
            ManBad err = supply_depth(m, inst->needs[k], steps + 1, &d);
            if (err.kind != MAN_OK) return err;
            if (d > deepest) deepest = d;
        }
    }
    *out = (deepest == 0) ? 0 : (deepest + 1);
    return ok();
}

static ManBad check_supplies(const Manifest *m) {
    for (size_t i = 0; i < m->supplies_len; ++i) {
        const ManSupply *x = &m->supplies[i];
        if (x->by != MAN_NONE && (size_t)x->by >= m->domains_len) {
            return bad_dangling("supply by", i);
        }
        for (size_t j = 0; j < x->under_len; ++j) {
            if ((size_t)x->under[j] >= m->supplies_len) return bad_dangling("supply under", i);
        }
        for (size_t j = 0; j < x->through_len; ++j) {
            if ((size_t)x->through[j] >= m->instances_len) return bad_dangling("supply through", i);
        }
    }
    // Only now: the depth walk follows other supplies' links, so all must be in range.
    for (size_t i = 0; i < m->supplies_len; ++i) {
        size_t depth = 0;
        ManBad err = supply_depth(m, i, 0, &depth);
        if (err.kind != MAN_OK) return err;
        if (depth == 0 && m->supplies[i].by != MAN_NONE) return bad_idx(MAN_BAD_SUPPLY_NO_ROOT, i);
    }
    return ok();
}

static bool has_u32(const uint32_t *arr, size_t len, uint32_t v) {
    for (size_t i = 0; i < len; ++i) {
        if (arr[i] == v) return true;
    }
    return false;
}

static size_t count_u32(const uint32_t *arr, size_t len, uint32_t v) {
    size_t c = 0;
    for (size_t i = 0; i < len; ++i) {
        if (arr[i] == v) ++c;
    }
    return c;
}

static ManBad check_instances(const Manifest *m) {
    for (size_t i = 0; i < m->instances_len; ++i) {
        const ManInstance *x = &m->instances[i];
        if (x->domain != MAN_NONE && (size_t)x->domain >= m->domains_len) {
            return bad_dangling("instance domain", i);
        }
        for (size_t j = 0; j < x->needs_len; ++j) {
            if ((size_t)x->needs[j] >= m->supplies_len) return bad_dangling("instance needs", i);
        }
        if (x->via != MAN_NONE && (size_t)x->via >= m->instances_len) {
            return bad_dangling("instance via", i);
        }
        bool through = (x->via != MAN_NONE && m->instances[x->via].translator);
        if (x->confined && !through) return bad_idx(MAN_BAD_CONFINED_WRONG, i);
        for (size_t j = 0; j < x->lines_len; ++j) {
            uint32_t l = x->lines[j];
            if (count_u32(x->lines, x->lines_len, l) > 1) return bad_id(MAN_BAD_LINE_TWICE, l);
            for (size_t prev = 0; prev < i; ++prev) {
                if (has_u32(m->instances[prev].lines, m->instances[prev].lines_len, l)) {
                    return bad_id(MAN_BAD_LINE_TWICE, l);
                }
            }
        }
        for (size_t j = 0; j < x->streams_len; ++j) {
            uint32_t s = x->streams[j];
            if (count_u32(x->streams, x->streams_len, s) > 1) return bad_id(MAN_BAD_STREAM_TWICE, s);
            for (size_t prev = 0; prev < i; ++prev) {
                if (m->instances[prev].via == x->via &&
                    has_u32(m->instances[prev].streams, m->instances[prev].streams_len, s)) {
                    return bad_id(MAN_BAD_STREAM_TWICE, s);
                }
            }
        }
        if (x->size == 0) continue;
        for (size_t j = 0; j < i; ++j) {
            const ManInstance *y = &m->instances[j];
            if (y->size == 0) continue;
            if (x->base < y->base + y->size && y->base < x->base + x->size) {
                return bad_pair(MAN_BAD_WINDOWS_MEET, j, i);
            }
            uint64_t a = x->base / MAN_PAGE;
            uint64_t b = (x->base + x->size - 1) / MAN_PAGE;
            uint64_t c = y->base / MAN_PAGE;
            uint64_t e = (y->base + y->size - 1) / MAN_PAGE;
            if (a <= e && c <= b && x->domain != y->domain) {
                return bad_pair(MAN_BAD_WINDOWS_MEET, j, i);
            }
        }
    }
    return ok();
}

static bool domain_holds_own(const Manifest *m, size_t d, bool require_spawn) {
    for (size_t i = 0; i < m->grants_len; ++i) {
        if ((size_t)m->grants[i].domain == d && m->grants[i].what.kind == MAN_WHAT_OWN) {
            if (!require_spawn || m->grants[i].what.own.spawn) return true;
        }
    }
    return false;
}

static bool domain_holds_child(const Manifest *m, size_t d, uint16_t child) {
    for (size_t i = 0; i < m->grants_len; ++i) {
        if ((size_t)m->grants[i].domain == d &&
            m->grants[i].what.kind == MAN_WHAT_CHILD &&
            m->grants[i].what.child == child) {
            return true;
        }
    }
    return false;
}

static ManBad check_grants(const Manifest *m) {
    for (size_t i = 0; i < m->grants_len; ++i) {
        const ManGrant *x = &m->grants[i];
        if ((size_t)x->domain >= m->domains_len) return bad_dangling("grant domain", i);
        for (size_t j = 0; j < i; ++j) {
            if (m->grants[j].domain == x->domain && m->grants[j].slot == x->slot) {
                return bad_idx(MAN_BAD_SLOT_TWICE, i);
            }
        }
        switch (x->what.kind) {
        case MAN_WHAT_PORT:
            if ((size_t)x->what.port >= m->instances_len) return bad_dangling("grant instance", i);
            if (m->instances[x->what.port].domain != x->domain) return bad_idx(MAN_BAD_PORT_IN_WRONG_DOMAIN, i);
            break;
        case MAN_WHAT_RECEIVED:
            if ((size_t)x->what.received >= m->instances_len) return bad_dangling("grant instance", i);
            break;
        case MAN_WHAT_CLIENT:
            if ((size_t)x->what.client >= m->endpoints_len) return bad_dangling("grant endpoint", i);
            break;
        case MAN_WHAT_SERVER:
            if ((size_t)x->what.server >= m->endpoints_len) return bad_dangling("grant endpoint", i);
            break;
        case MAN_WHAT_CHILD:
            if ((size_t)x->what.child >= m->domains_len) return bad_dangling("grant child", i);
            if (m->domains[x->what.child].parent != x->domain) return bad_idx(MAN_BAD_CHILD_MISPLACED, i);
            break;
        case MAN_WHAT_OWN:
        case MAN_WHAT_MEMORY:
        case MAN_WHAT_BUFFER:
        case MAN_WHAT_RING:
        case MAN_WHAT_TRAP:
        case MAN_WHAT_WINDOW:
            break;
        }
    }
    for (size_t i = 0; i < m->domains_len; ++i) {
        const ManDomain *d = &m->domains[i];
        if (d->budget > 0 && !domain_holds_own(m, i, false)) return bad_idx(MAN_BAD_BUDGET_UNUSABLE, i);
        if (d->parent == MAN_NONE) continue;
        if (!domain_holds_child(m, d->parent, (uint16_t)i)) return bad_idx(MAN_BAD_CHILD_MISPLACED, i);
        if (!domain_holds_own(m, d->parent, true)) return bad_idx(MAN_BAD_PARENT_CANT_SPAWN, i);
    }
    return ok();
}

static ManBad check_calls(const Manifest *m) {
    if (m->domains_len > MAN_MAX_DOMAINS) return (ManBad){ .kind = MAN_BAD_TOO_MANY_DOMAINS };
    uint64_t reach[MAN_MAX_DOMAINS] = {};
    for (size_t i = 0; i < m->endpoints_len; ++i) {
        uint16_t e = (uint16_t)i;
        bool has_server = false;
        uint16_t server_dom = 0;
        for (size_t j = 0; j < m->grants_len; ++j) {
            if (m->grants[j].what.kind == MAN_WHAT_SERVER && m->grants[j].what.server == e) {
                if (has_server) return bad_idx(MAN_BAD_TWO_SERVERS, i);
                has_server = true;
                server_dom = m->grants[j].domain;
            }
        }
        if (!has_server) return bad_idx(MAN_BAD_NO_SERVER, i);
        size_t clients = 0;
        for (size_t j = 0; j < m->grants_len; ++j) {
            if (m->grants[j].what.kind == MAN_WHAT_CLIENT && m->grants[j].what.client == e) {
                if (m->grants[j].domain == server_dom) return bad_idx(MAN_BAD_CALLS_ITSELF, i);
                reach[m->grants[j].domain] |= (1ULL << server_dom);
                ++clients;
            }
        }
        if (clients == 0) return bad_idx(MAN_BAD_NO_CLIENT, i);
    }
    for (size_t k = 0; k < m->domains_len; ++k) {
        uint64_t via = reach[k];
        for (size_t d = 0; d < m->domains_len; ++d) {
            if (reach[d] & (1ULL << k)) reach[d] |= via;
        }
    }
    for (size_t d = 0; d < m->domains_len; ++d) {
        if (reach[d] & (1ULL << d)) return bad_idx(MAN_BAD_CALL_CYCLE, d);
    }
    for (size_t i = 0; i < m->grants_len; ++i) {
        if (m->grants[i].what.kind != MAN_WHAT_TRAP) continue;
        uint32_t fn = m->grants[i].what.trap.function;
        if (fn == 0) return bad_idx(MAN_BAD_TRAP, i);
        for (size_t j = 0; j < i; ++j) {
            if (m->grants[j].what.kind == MAN_WHAT_TRAP && m->grants[j].what.trap.function == fn) {
                return bad_idx(MAN_BAD_TRAP, i);
            }
        }
    }
    return ok();
}

ManBad manifest_validate(const Manifest *m) {
    ManBad err = check_domains(m);
    if (err.kind != MAN_OK) return err;
    err = check_supplies(m);
    if (err.kind != MAN_OK) return err;
    err = check_instances(m);
    if (err.kind != MAN_OK) return err;
    err = check_grants(m);
    if (err.kind != MAN_OK) return err;
    return check_calls(m);
}

uint64_t manifest_total_budget(const Manifest *m) {
    uint64_t sum = 0;
    for (size_t i = 0; i < m->domains_len; ++i) {
        sum += m->domains[i].budget;
    }
    return sum;
}
