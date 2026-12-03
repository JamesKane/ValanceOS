// SPDX-License-Identifier: BSD-2-Clause
// machc: machine descriptions in, checked C23 manifests and reports out.
//   machc <machine-dir> <out-dir>          generate every chip
//   machc --check <file> <machine-dir>     check one chip, print its errors
#include "../../runtime/manifest/chips.h"
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

// ---- Small utilities -------------------------------------------------------

// machc runs once and exits, so most of what it builds is never freed by hand. Every
// block is kept on one list instead and released when the process exits, which keeps
// the host sanitizer runs (T.8) free of leak reports. Free a block early with xfree.
typedef union MemBlock {
    struct {
        union MemBlock *prev, *next;
    } link;
    max_align_t align;
} MemBlock;

static MemBlock g_blocks = { .link = { &g_blocks, &g_blocks } };
static bool g_blocks_at_exit;

static void mem_release_all(void) {
    while (g_blocks.link.next != &g_blocks) {
        MemBlock *b = g_blocks.link.next;
        g_blocks.link.next = b->link.next;
        free(b);
    }
    g_blocks.link.prev = &g_blocks;
}

static void mem_link(MemBlock *b) {
    if (!g_blocks_at_exit) {
        g_blocks_at_exit = true;
        atexit(mem_release_all);
    }
    b->link.prev = &g_blocks;
    b->link.next = g_blocks.link.next;
    b->link.next->link.prev = b;
    g_blocks.link.next = b;
}

static void mem_unlink(MemBlock *b) {
    b->link.prev->link.next = b->link.next;
    b->link.next->link.prev = b->link.prev;
}

static void *xrealloc(void *ptr, size_t n) {
    MemBlock *old = ptr ? (MemBlock *)ptr - 1 : nullptr;
    if (old) mem_unlink(old);
    MemBlock *b = n <= SIZE_MAX - sizeof(MemBlock) ? realloc(old, sizeof(MemBlock) + n) : nullptr;
    if (!b) {
        if (old) mem_link(old);
        fprintf(stderr, "machc: out of memory\n");
        exit(2);
    }
    mem_link(b);
    return b + 1;
}

static void *xmalloc(size_t n) {
    return xrealloc(nullptr, n);
}

static void *xcalloc(size_t cnt, size_t sz) {
    if (sz && cnt > SIZE_MAX / sz) {
        fprintf(stderr, "machc: out of memory\n");
        exit(2);
    }
    void *p = xmalloc(cnt * sz);
    memset(p, 0, cnt * sz);
    return p;
}

static void xfree(void *ptr) {
    if (!ptr) return;
    MemBlock *b = (MemBlock *)ptr - 1;
    mem_unlink(b);
    free(b);
}

static char *xstrdup(const char *s) {
    size_t n = strlen(s);
    char *p = xmalloc(n + 1);
    memcpy(p, s, n + 1);
    return p;
}

static char *xstrndup(const char *s, size_t n) {
    char *p = xmalloc(n + 1);
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

[[gnu::format(printf, 1, 2)]] static char *xasprintf(const char *fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(nullptr, 0, fmt, ap);
    va_end(ap);
    char *buf = xmalloc((size_t)n + 1);
    vsnprintf(buf, (size_t)n + 1, fmt, ap2);
    va_end(ap2);
    return buf;
}

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} StrBuf;

static void sb_append(StrBuf *sb, const char *s, size_t n) {
    if (sb->len + n + 1 > sb->cap) {
        size_t nc = sb->cap ? sb->cap * 2 : 1024;
        while (nc < sb->len + n + 1) nc *= 2;
        sb->data = xrealloc(sb->data, nc);
        sb->cap = nc;
    }
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
}

static void sb_puts(StrBuf *sb, const char *s) {
    sb_append(sb, s, strlen(s));
}

[[gnu::format(printf, 2, 3)]] static void sb_printf(StrBuf *sb, const char *fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(nullptr, 0, fmt, ap);
    va_end(ap);
    if (n > 0) {
        if (sb->len + (size_t)n + 1 > sb->cap) {
            size_t nc = sb->cap ? sb->cap * 2 : 1024;
            while (nc < sb->len + (size_t)n + 1) nc *= 2;
            sb->data = xrealloc(sb->data, nc);
            sb->cap = nc;
        }
        vsnprintf(sb->data + sb->len, (size_t)n + 1, fmt, ap2);
        sb->len += (size_t)n;
    }
    va_end(ap2);
}

typedef struct {
    char **items;
    size_t len;
    size_t cap;
} StrVec;

static void sv_push(StrVec *v, char *s) {
    if (v->len == v->cap) {
        v->cap = v->cap ? v->cap * 2 : 8;
        v->items = xrealloc(v->items, v->cap * sizeof(*v->items));
    }
    v->items[v->len++] = s;
}

static bool sv_contains(const StrVec *v, const char *s) {
    for (size_t i = 0; i < v->len; ++i) {
        if (strcmp(v->items[i], s) == 0) return true;
    }
    return false;
}

static void sv_push_uniq(StrVec *v, const char *s) {
    if (!sv_contains(v, s)) sv_push(v, xstrdup(s));
}

static char *sv_join(const StrVec *v, size_t from, const char *sep) {
    StrBuf sb = {};
    for (size_t i = from; i < v->len; ++i) {
        if (i > from) sb_puts(&sb, sep);
        sb_puts(&sb, v->items[i]);
    }
    return sb.data ? sb.data : xstrdup("");
}

static int cmp_str_ptr(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static char *read_file_text(const char *path, bool required) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (required) {
            fprintf(stderr, "machc: %s: %s\n", path, strerror(errno));
            exit(2);
        }
        return nullptr;
    }
    // Read to the end rather than ask for a size: a pipe has none.
    size_t len = 0, cap = 4096;
    char *buf = xmalloc(cap);
    for (;;) {
        size_t got = fread(buf + len, 1, cap - len - 1, f);
        len += got;
        if (got == 0) break;
        if (len + 1 == cap) {
            cap *= 2;
            buf = xrealloc(buf, cap);
        }
    }
    if (ferror(f)) {
        fprintf(stderr, "machc: %s: read failed\n", path);
        exit(2);
    }
    fclose(f);
    buf[len] = '\0';
    // The text is handled as a C string. A NUL would silently end the file early.
    if (strlen(buf) != len) {
        fprintf(stderr, "machc: %s: a NUL byte in the text\n", path);
        exit(2);
    }
    return buf;
}

static void write_file_text(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "machc: %s: %s\n", path, strerror(errno));
        exit(2);
    }
    size_t n = strlen(text);
    if (n > 0 && fwrite(text, 1, n, f) != n) {
        fprintf(stderr, "machc: %s: write failed\n", path);
        exit(2);
    }
    fclose(f);
}

// ---- AST / Parser ----------------------------------------------------------

typedef struct Node Node;
typedef struct {
    Node *items;
    size_t len;
    size_t cap;
} NodeVec;

struct Node {
    StrVec head;
    size_t line;
    NodeVec kids;
    StrVec raw;
};

static void nv_push(NodeVec *v, Node n) {
    if (v->len == v->cap) {
        v->cap = v->cap ? v->cap * 2 : 8;
        v->items = xrealloc(v->items, v->cap * sizeof(*v->items));
    }
    v->items[v->len++] = n;
}

static Node node_clone(const Node *n) {
    Node c = { .line = n->line };
    for (size_t i = 0; i < n->head.len; ++i) sv_push(&c.head, xstrdup(n->head.items[i]));
    for (size_t i = 0; i < n->raw.len; ++i) sv_push(&c.raw, xstrdup(n->raw.items[i]));
    for (size_t i = 0; i < n->kids.len; ++i) nv_push(&c.kids, node_clone(&n->kids.items[i]));
    return c;
}

static const char *ltrim(const char *s) {
    while (*s == ' ' || *s == '\t' || *s == '\r') ++s;
    return s;
}

static char *trim_comment_and_ws(const char *raw) {
    const char *c = strstr(raw, " #");
    size_t len = c ? (size_t)(c - raw) : strlen(raw);
    const char *a = raw;
    while (len > 0 && (*a == ' ' || *a == '\t' || *a == '\r')) {
        ++a;
        --len;
    }
    while (len > 0 && (a[len - 1] == ' ' || a[len - 1] == '\t' || a[len - 1] == '\r')) { --len; }
    return xstrndup(a, len);
}

static StrVec split_ws(const char *s) {
    StrVec out = {};
    while (*s) {
        while (*s && isspace((unsigned char)*s)) ++s;
        if (!*s) break;
        const char *start = s;
        while (*s && !isspace((unsigned char)*s)) ++s;
        sv_push(&out, xstrndup(start, (size_t)(s - start)));
    }
    return out;
}

static NodeVec parse_block(char **lines, size_t nlines, size_t *idx) {
    NodeVec out = {};
    while (*idx < nlines) {
        const char *raw = lines[*idx];
        size_t line = *idx + 1;
        ++(*idx);
        char *t = trim_comment_and_ws(raw);
        if (t[0] == '\0' || t[0] == '#') {
            xfree(t);
            continue;
        }
        if (strcmp(t, "}") == 0) {
            xfree(t);
            return out;
        }
        if (strcmp(t, "rust {") == 0) {
            size_t indent = (size_t)(ltrim(raw) - raw);
            Node n = { .line = line };
            sv_push(&n.head, xstrdup("rust"));
            while (*idx < nlines) {
                const char *l = lines[*idx];
                ++(*idx);
                const char *lt = ltrim(l);
                size_t li = (size_t)(lt - l);
                if (lt[0] == '}' && (lt[1] == '\0' || isspace((unsigned char)lt[1])) && li == indent) {
                    const char *rest = lt + 1;
                    while (*rest && isspace((unsigned char)*rest)) ++rest;
                    if (*rest == '\0') break;
                }
                size_t strip = indent + 2;
                size_t k = 0;
                while (k < strip && l[k] == ' ') ++k;
                sv_push(&n.raw, xstrdup(k == strip ? l + strip : l));
            }
            nv_push(&out, n);
            xfree(t);
            continue;
        }
        size_t tlen = strlen(t);
        bool open = false;
        if (tlen > 0 && t[tlen - 1] == '{') {
            open = true;
            t[--tlen] = '\0';
            while (tlen > 0 && isspace((unsigned char)t[tlen - 1])) t[--tlen] = '\0';
        }
        Node n = { .head = split_ws(t), .line = line };
        if (open) n.kids = parse_block(lines, nlines, idx);
        nv_push(&out, n);
        xfree(t);
    }
    return out;
}

static NodeVec parse_text(const char *text) {
    StrVec lines = {};
    const char *p = text;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len > 0 && p[len - 1] == '\r') --len;
        sv_push(&lines, xstrndup(p, len));
        if (!nl) break;
        p = nl + 1;
    }
    size_t idx = 0;
    return parse_block(lines.items, lines.len, &idx);
}

static char *str_replace_all(const char *s, const char *from, const char *to) {
    size_t flen = strlen(from);
    size_t tlen = strlen(to);
    StrBuf sb = {};
    const char *p = s;
    while (true) {
        const char *m = strstr(p, from);
        if (!m) {
            sb_puts(&sb, p);
            break;
        }
        sb_append(&sb, p, (size_t)(m - p));
        sb_append(&sb, to, tlen);
        p = m + flen;
    }
    return sb.data ? sb.data : xstrdup("");
}

static void subst_nodes(NodeVec *nv, const char *var, const char *val) {
    for (size_t i = 0; i < nv->len; ++i) {
        Node *n = &nv->items[i];
        for (size_t j = 0; j < n->head.len; ++j) {
            char *r = str_replace_all(n->head.items[j], var, val);
            xfree(n->head.items[j]);
            n->head.items[j] = r;
        }
        subst_nodes(&n->kids, var, val);
    }
}

static bool parse_num(const char *s, uint64_t *out);

[[noreturn]] [[gnu::format(printf, 2, 3)]] static void die_line(size_t line, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "machc: line %zu: ", line);
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    exit(2);
}

// What may start a line in one place, and the fewest words such a line has. Every
// reader below indexes a line's words on the strength of this check.
typedef struct {
    const char *word;
    size_t min;
} Shape;

static void need_shape(const Node *k, const Shape *table, size_t n, const char *where) {
    if (k->head.len == 0) die_line(k->line, "a line with no words");
    for (size_t i = 0; i < n; ++i) {
        if (strcmp(k->head.items[0], table[i].word) != 0) continue;
        if (k->head.len < table[i].min) die_line(k->line, "%s needs %zu words", table[i].word, table[i].min);
        return;
    }
    die_line(k->line, "unknown%s: %s", where, k->head.items[0]);
}
#define NEED_SHAPE(k, table, where) need_shape((k), (table), sizeof(table) / sizeof((table)[0]), (where))

static const Shape IN_MACHINE[] = {
    { "isa", 2 },
    { "ids", 2 },
    { "limit", 3 },
    { "block", 4 },
    { "nests", 3 },
    { "coverage", 2 },
    { "unclaimed", 2 },
    { "supply", 3 },
    { "instance", 2 },
    { "class", 2 },
    { "wire", 2 },
    { "protocol", 1 },
    { "sequence", 1 },
    { "domain", 2 },
    { "reexport", 2 },
    { "rust", 1 },
    { "idle", 1 },
    { "timer", 1 },
    { "critical", 1 },
};
static const Shape IN_INSTANCE[] = {
    { "regs", 3 },
    { "needs", 1 },
    { "domain", 2 },
    { "master", 2 },
    { "translator", 1 },
    { "group", 1 },
    { "sees", 1 },
    { "snoops", 1 },
    { "within", 2 },
    { "addr-or", 2 },
    { "param", 3 },
    { "source", 1 },
    { "lines", 2 },
    { "streams", 1 },
};
static const Shape IN_CLASS[] = {
    { "reg", 4 },
    { "bits", 2 },
    { "values", 2 },
    { "quiet", 3 },
    { "params", 2 },
    { "lifecycle", 1 },
};
// A grant is `name kind ...`: these go by the second word, and count the whole line.
static const Shape GRANTS[] = {
    { "own", 3 },
    { "port", 3 },
    { "memory", 4 },
    { "buffer", 3 },
    { "ring", 4 },
    { "endpoint", 3 },
    { "server", 3 },
    { "trap", 3 },
    { "window", 2 },
    { "received", 3 },
    { "seq", 2 },
    { "value", 2 },
};

static void need_domain_shape(const Node *d) {
    for (size_t i = 0; i < d->kids.len; ++i) {
        const Node *g = &d->kids.items[i];
        if (g->head.len == 0) die_line(g->line, "a line with no words");
        const char *f0 = g->head.items[0];
        if (strcmp(f0, "budget") == 0 || strcmp(f0, "image") == 0) {
            if (g->head.len < 2) die_line(g->line, "%s needs 2 words", f0);
            continue;
        }
        if (g->head.len < 2) die_line(g->line, "a grant needs a kind");
        bool known = false;
        for (size_t t = 0; t < sizeof(GRANTS) / sizeof(GRANTS[0]); ++t) {
            if (strcmp(g->head.items[1], GRANTS[t].word) != 0) continue;
            if (g->head.len < GRANTS[t].min) die_line(g->line, "a %s grant needs %zu words", GRANTS[t].word, GRANTS[t].min);
            known = true;
        }
        if (!known) die_line(g->line, "unknown grant: %s", g->head.items[1]);
    }
}

static NodeVec expand_nodes(NodeVec nv) {
    NodeVec out = {};
    for (size_t i = 0; i < nv.len; ++i) {
        Node *n = &nv.items[i];
        if (n->head.len > 0 && n->head.len < 4 && strcmp(n->head.items[0], "for") == 0) {
            die_line(n->line, "for needs 4 words");
        }
        if (n->head.len >= 4 && strcmp(n->head.items[0], "for") == 0) {
            char *var = xasprintf("{%s}", n->head.items[1]);
            const char *dots = strstr(n->head.items[3], "..");
            if (!dots) {
                fprintf(stderr, "machc: bad for range: %s\n", n->head.items[3]);
                exit(2);
            }
            char *sa = xstrndup(n->head.items[3], (size_t)(dots - n->head.items[3]));
            uint64_t a = 0, b = 0;
            if (!parse_num(sa, &a) || !parse_num(dots + 2, &b)) {
                fprintf(stderr, "machc: bad for range numbers\n");
                exit(2);
            }
            xfree(sa);
            for (uint64_t v = a; v < b; ++v) {
                char vbuf[32];
                snprintf(vbuf, sizeof(vbuf), "%" PRIu64, v);
                NodeVec kids = {};
                for (size_t k = 0; k < n->kids.len; ++k) nv_push(&kids, node_clone(&n->kids.items[k]));
                subst_nodes(&kids, var, vbuf);
                NodeVec ex = expand_nodes(kids);
                for (size_t k = 0; k < ex.len; ++k) nv_push(&out, ex.items[k]);
            }
            xfree(var);
        } else {
            Node c = *n;
            c.kids = expand_nodes(n->kids);
            nv_push(&out, c);
        }
    }
    return out;
}

static const char *rfind_str(const char *s, const char *needle) {
    size_t nlen = strlen(needle);
    const char *found = nullptr;
    const char *p = s;
    while ((p = strstr(p, needle)) != nullptr) {
        found = p;
        p += nlen;
    }
    return found;
}

static bool parse_num(const char *s, uint64_t *out) {
    const char *p = nullptr;
    if ((p = strrchr(s, '|')) != nullptr) {
        char *a = xstrndup(s, (size_t)(p - s));
        uint64_t va = 0, vb = 0;
        bool ok = parse_num(a, &va) && parse_num(p + 1, &vb);
        xfree(a);
        if (ok) *out = va | vb;
        return ok;
    }
    if ((p = rfind_str(s, "<<")) != nullptr) {
        char *a = xstrndup(s, (size_t)(p - s));
        uint64_t va = 0, vb = 0;
        bool ok = parse_num(a, &va) && parse_num(p + 2, &vb);
        xfree(a);
        if (ok && vb >= 64) return false;
        if (ok) *out = va << vb;
        return ok;
    }
    if ((p = strrchr(s, '+')) != nullptr) {
        char *a = xstrndup(s, (size_t)(p - s));
        uint64_t va = 0, vb = 0;
        bool ok = parse_num(a, &va) && parse_num(p + 1, &vb);
        xfree(a);
        if (ok) *out = va + vb;
        return ok;
    }
    if ((p = strrchr(s, '*')) != nullptr) {
        char *a = xstrndup(s, (size_t)(p - s));
        uint64_t va = 0, vb = 0;
        bool ok = parse_num(a, &va) && parse_num(p + 1, &vb);
        xfree(a);
        if (ok) *out = va * vb;
        return ok;
    }
    // Only `0x` and hex digits, or decimal digits, with `_` between them. strtoull
    // alone would also take a sign, a second prefix, spaces, and an empty `0x`.
    bool hex = (s[0] == '0' && s[1] == 'x');
    uint64_t v = 0;
    size_t digits = 0;
    for (const char *q = hex ? s + 2 : s; *q; ++q) {
        if (*q == '_') continue;
        uint64_t d = 0;
        if (*q >= '0' && *q <= '9') d = (uint64_t)(*q - '0');
        else if (hex && *q >= 'a' && *q <= 'f') d = (uint64_t)(*q - 'a') + 10;
        else if (hex && *q >= 'A' && *q <= 'F') d = (uint64_t)(*q - 'A') + 10;
        else return false;
        uint64_t base = hex ? 16 : 10;
        if (v > (UINT64_MAX - d) / base) return false;
        v = v * base + d;
        ++digits;
    }
    if (digits == 0) return false;
    *out = v;
    return true;
}

static uint64_t must_num(const char *s) {
    uint64_t v = 0;
    if (!parse_num(s, &v)) {
        fprintf(stderr, "machc: not a number: %s\n", s);
        exit(2);
    }
    return v;
}

// ---- Model -----------------------------------------------------------------

typedef struct {
    char *name;
    uint64_t off;
} ClassReg;
typedef struct {
    char *name;
} ClassParam;

typedef struct {
    char *name;
    bool opaque;
    ClassReg *regs;
    size_t regs_len;
    size_t quiets_len;
    char *params_trait;
    ClassParam *params;
    size_t params_len;
} Class;

typedef struct {
    char *name;
    size_t line;
    char *cls;
    char *ty;
    uint64_t base;
    uint64_t size;
    StrVec needs;
    char *domain;
    char *master;
    char *via;
    char *tables;
    bool translator;
    bool group;
    StrVec sees;
    char *observed;
    bool snoops;
    char *within;
    bool has_addr_or;
    uint64_t addr_or;
    StrVec param_names;
    StrVec param_vals;
    uint32_t id;
    uint64_t va;
    char *source;
    bool has_lines;
    uint64_t *lines;
    size_t lines_len;
    bool lines_unknown;
    uint64_t *streams;
    size_t streams_len;
} Instance;

typedef struct {
    char *name;
    size_t line;
    char *kind;
    char *by;
    StrVec under;
    StrVec through;
    bool root;
    char *note;
} Supply;

typedef struct {
    char *name;
    uint64_t base;
    uint64_t size;
} Block;
typedef struct {
    char *a;
    char *b;
    char *note;
} Nest;
typedef struct {
    char *name;
    char *why;
} Unclaimed;

typedef struct {
    char *name;
    char *isa;
    uint32_t id_base;
    size_t parents_limit;
    Block *blocks;
    size_t blocks_len;
    size_t blocks_cap;
    Nest *nests;
    size_t nests_len;
    size_t nests_cap;
    Supply *supplies;
    size_t supplies_len;
    size_t supplies_cap;
    Instance *instances;
    size_t instances_len;
    size_t instances_cap;
    Class *classes;
    size_t classes_len;
    size_t classes_cap;
    NodeVec domains;
    StrVec idle;
    StrVec timers;
    StrVec lines_critical;
    size_t glue_lines;
    bool complete;
    Unclaimed *unclaimed;
    size_t unclaimed_len;
    size_t unclaimed_cap;
} Chip;

static Class class_of(const Node *n) {
    if (n->head.len < 2) die_line(n->line, "class needs 2 words");
    Class c = { .name = xstrdup(n->head.items[1]) };
    if (n->head.len >= 3 && strcmp(n->head.items[2], "opaque") == 0) {
        if (n->head.len < 4) die_line(n->line, "an opaque class needs 4 words");
        c.opaque = true;
        return c;
    }
    for (size_t i = 0; i < n->kids.len; ++i) {
        const Node *k = &n->kids.items[i];
        NEED_SHAPE(k, IN_CLASS, " in class");
        const char *h0 = k->head.items[0];
        if (strcmp(h0, "reg") == 0) {
            c.regs = xrealloc(c.regs, (c.regs_len + 1) * sizeof(*c.regs));
            c.regs[c.regs_len++] = (ClassReg){ .name = xstrdup(k->head.items[1]), .off = must_num(k->head.items[2]) };
        } else if (strcmp(h0, "quiet") == 0) {
            ++c.quiets_len;
        } else if (strcmp(h0, "params") == 0) {
            c.params_trait = xstrdup(k->head.items[1]);
            for (size_t j = 2; j < k->head.len; ++j) {
                const char *colon = strchr(k->head.items[j], ':');
                if (!colon) die_line(k->line, "a param is name:type, not %s", k->head.items[j]);
                c.params = xrealloc(c.params, (c.params_len + 1) * sizeof(*c.params));
                c.params[c.params_len++] = (ClassParam){ .name = xstrndup(k->head.items[j], (size_t)(colon - k->head.items[j])) };
            }
        }
    }
    return c;
}

static void chip_push_block(Chip *c, const char *name, uint64_t base, uint64_t size) {
    if (c->blocks_len == c->blocks_cap) {
        c->blocks_cap = c->blocks_cap ? c->blocks_cap * 2 : 16;
        c->blocks = xrealloc(c->blocks, c->blocks_cap * sizeof(*c->blocks));
    }
    c->blocks[c->blocks_len++] = (Block){ xstrdup(name), base, size };
}

static Chip read_chip(const NodeVec *nodes, const char *maps_dir) {
    const Node *top = nullptr;
    for (size_t i = 0; i < nodes->len; ++i) {
        if (nodes->items[i].head.len > 0 && strcmp(nodes->items[i].head.items[0], "machine") == 0) {
            top = &nodes->items[i];
            break;
        }
    }
    if (!top) {
        fprintf(stderr, "machc: no machine block\n");
        exit(2);
    }
    if (top->head.len < 2) die_line(top->line, "machine needs a name");
    Chip c = { .name = xstrdup(top->head.items[1]), .parents_limit = 8 };

    char *map_path = xasprintf("%s/%s.map", maps_dir, c.name);
    char *map_text = read_file_text(map_path, false);
    xfree(map_path);
    if (map_text) {
        const char *p = map_text;
        while (*p) {
            const char *nl = strchr(p, '\n');
            size_t len = nl ? (size_t)(nl - p) : strlen(p);
            char *line = xstrndup(p, len);
            StrVec f = split_ws(line);
            if (f.len >= 3) chip_push_block(&c, f.items[0], must_num(f.items[1]), must_num(f.items[2]));
            xfree(line);
            if (!nl) break;
            p = nl + 1;
        }
        xfree(map_text);
    }

    for (size_t i = 0; i < top->kids.len; ++i) {
        const Node *k = &top->kids.items[i];
        NEED_SHAPE(k, IN_MACHINE, "");
        const StrVec *h = &k->head;
        const char *h0 = h->items[0];
        if (strcmp(h0, "isa") == 0) {
            c.isa = xstrdup(h->items[1]);
        } else if (strcmp(h0, "ids") == 0) {
            c.id_base = (uint32_t)must_num(h->items[1]);
        } else if (strcmp(h0, "limit") == 0) {
            c.parents_limit = (size_t)must_num(h->items[2]);
        } else if (strcmp(h0, "block") == 0) {
            chip_push_block(&c, h->items[1], must_num(h->items[2]), must_num(h->items[3]));
        } else if (strcmp(h0, "nests") == 0) {
            if (c.nests_len == c.nests_cap) {
                c.nests_cap = c.nests_cap ? c.nests_cap * 2 : 8;
                c.nests = xrealloc(c.nests, c.nests_cap * sizeof(*c.nests));
            }
            c.nests[c.nests_len++] = (Nest){ xstrdup(h->items[1]), xstrdup(h->items[2]), sv_join(h, 3, " ") };
        } else if (strcmp(h0, "coverage") == 0) {
            c.complete = (strcmp(h->items[1], "complete") == 0);
        } else if (strcmp(h0, "unclaimed") == 0) {
            if (c.unclaimed_len == c.unclaimed_cap) {
                c.unclaimed_cap = c.unclaimed_cap ? c.unclaimed_cap * 2 : 8;
                c.unclaimed = xrealloc(c.unclaimed, c.unclaimed_cap * sizeof(*c.unclaimed));
            }
            c.unclaimed[c.unclaimed_len++] = (Unclaimed){ xstrdup(h->items[1]), sv_join(h, 2, " ") };
        } else if (strcmp(h0, "supply") == 0) {
            Supply s = { .name = xstrdup(h->items[1]), .line = k->line, .kind = xstrdup(h->items[2]) };
            if (strcmp(s.kind, "power") != 0 && strcmp(s.kind, "clock") != 0 && strcmp(s.kind, "reset") != 0) {
                die_line(k->line, "supply kind %s", s.kind);
            }
            for (size_t j = 3; j < h->len;) {
                bool takes = strcmp(h->items[j], "by") == 0 || strcmp(h->items[j], "under") == 0 || strcmp(h->items[j], "through") == 0;
                if (takes && j + 1 >= h->len) die_line(k->line, "nothing after %s", h->items[j]);
                if (strcmp(h->items[j], "root") == 0) {
                    s.root = true;
                    j += 1;
                } else if (strcmp(h->items[j], "by") == 0) {
                    s.by = xstrdup(h->items[j + 1]);
                    j += 2;
                } else if (strcmp(h->items[j], "under") == 0) {
                    sv_push(&s.under, xstrdup(h->items[j + 1]));
                    j += 2;
                } else if (strcmp(h->items[j], "through") == 0) {
                    sv_push(&s.through, xstrdup(h->items[j + 1]));
                    j += 2;
                } else if (strcmp(h->items[j], "note") == 0) {
                    s.note = sv_join(h, j + 1, " ");
                    j = h->len;
                } else {
                    fprintf(stderr, "machc: line %zu: unknown in supply: %s\n", k->line, h->items[j]);
                    exit(2);
                }
            }
            if (c.supplies_len == c.supplies_cap) {
                c.supplies_cap = c.supplies_cap ? c.supplies_cap * 2 : 16;
                c.supplies = xrealloc(c.supplies, c.supplies_cap * sizeof(*c.supplies));
            }
            c.supplies[c.supplies_len++] = s;
        } else if (strcmp(h0, "instance") == 0) {
            Instance x = { .name = xstrdup(h->items[1]), .line = k->line, .tables = xstrdup("kernel") };
            for (size_t j = 2; j < h->len; j += 2) {
                if (j + 1 >= h->len) die_line(k->line, "nothing after %s", h->items[j]);
                if (strcmp(h->items[j], "class") == 0) x.cls = xstrdup(h->items[j + 1]);
                else if (strcmp(h->items[j], "type") == 0) x.ty = xstrdup(h->items[j + 1]);
                else {
                    fprintf(stderr, "machc: line %zu: unknown in instance: %s\n", k->line, h->items[j]);
                    exit(2);
                }
            }
            for (size_t a = 0; a < k->kids.len; ++a) {
                NEED_SHAPE(&k->kids.items[a], IN_INSTANCE, " in instance");
                const StrVec *f = &k->kids.items[a].head;
                const char *f0 = f->items[0];
                if (strcmp(f0, "regs") == 0) {
                    x.base = must_num(f->items[1]);
                    x.size = must_num(f->items[2]);
                } else if (strcmp(f0, "needs") == 0) {
                    for (size_t j = 1; j < f->len; ++j) sv_push(&x.needs, xstrdup(f->items[j]));
                } else if (strcmp(f0, "domain") == 0) {
                    x.domain = xstrdup(f->items[1]);
                } else if (strcmp(f0, "master") == 0) {
                    x.master = xstrdup(f->items[1]);
                    for (size_t j = 2; j < f->len; j += 2) {
                        if (j + 1 >= f->len) die_line(k->kids.items[a].line, "nothing after %s", f->items[j]);
                        if (strcmp(f->items[j], "via") == 0) x.via = xstrdup(f->items[j + 1]);
                        else if (strcmp(f->items[j], "tables") == 0) x.tables = xstrdup(f->items[j + 1]);
                        else die_line(k->kids.items[a].line, "unknown in master: %s", f->items[j]);
                    }
                } else if (strcmp(f0, "translator") == 0) x.translator = true;
                else if (strcmp(f0, "group") == 0) x.group = true;
                else if (strcmp(f0, "sees") == 0) {
                    size_t at = f->len;
                    for (size_t j = 1; j < f->len; ++j) {
                        if (strcmp(f->items[j], "observed") == 0) {
                            at = j;
                            break;
                        }
                    }
                    for (size_t j = 1; j < at; ++j) sv_push(&x.sees, xstrdup(f->items[j]));
                    if (at < f->len) x.observed = sv_join(f, at + 1, " ");
                } else if (strcmp(f0, "snoops") == 0) x.snoops = true;
                else if (strcmp(f0, "within") == 0) x.within = xstrdup(f->items[1]);
                else if (strcmp(f0, "addr-or") == 0) {
                    x.has_addr_or = true;
                    x.addr_or = must_num(f->items[1]);
                } else if (strcmp(f0, "param") == 0) {
                    sv_push(&x.param_names, xstrdup(f->items[1]));
                    sv_push(&x.param_vals, xstrdup(f->items[2]));
                } else if (strcmp(f0, "source") == 0) {
                    x.source = sv_join(f, 1, " ");
                } else if (strcmp(f0, "lines") == 0) {
                    x.has_lines = true;
                    if (strcmp(f->items[1], "none") == 0) { /* empty */
                    } else if (strcmp(f->items[1], "unknown") == 0) {
                        x.lines_unknown = true;
                    } else {
                        x.lines_len = f->len - 1;
                        x.lines = xmalloc(x.lines_len * sizeof(uint64_t));
                        for (size_t j = 0; j < x.lines_len; ++j) x.lines[j] = must_num(f->items[1 + j]);
                    }
                } else if (strcmp(f0, "streams") == 0) {
                    x.streams_len = f->len - 1;
                    x.streams = xmalloc(x.streams_len * sizeof(uint64_t));
                    for (size_t j = 0; j < x.streams_len; ++j) x.streams[j] = must_num(f->items[1 + j]);
                }
            }
            if (c.instances_len == c.instances_cap) {
                c.instances_cap = c.instances_cap ? c.instances_cap * 2 : 16;
                c.instances = xrealloc(c.instances, c.instances_cap * sizeof(*c.instances));
            }
            c.instances[c.instances_len++] = x;
        } else if (strcmp(h0, "class") == 0) {
            if (c.classes_len == c.classes_cap) {
                c.classes_cap = c.classes_cap ? c.classes_cap * 2 : 8;
                c.classes = xrealloc(c.classes, c.classes_cap * sizeof(*c.classes));
            }
            c.classes[c.classes_len++] = class_of(k);
        } else if (strcmp(h0, "domain") == 0) {
            need_domain_shape(k);
            nv_push(&c.domains, node_clone(k));
        } else if (strcmp(h0, "rust") == 0) {
            c.glue_lines += k->raw.len;
        } else if (strcmp(h0, "idle") == 0) {
            sv_push(&c.idle, sv_join(h, 1, " "));
        } else if (strcmp(h0, "timer") == 0) {
            sv_push(&c.timers, sv_join(h, 1, " "));
        } else if (strcmp(h0, "critical") == 0) {
            sv_push(&c.lines_critical, sv_join(h, 1, " "));
        }
    }
    return c;
}

// ---- Derived facts ---------------------------------------------------------

static constexpr uint64_t PAGE = 4096;
static constexpr size_t MAX_DEPTH = 8;

static const Instance *chip_inst(const Chip *c, const char *n) {
    for (size_t i = 0; i < c->instances_len; ++i) {
        if (strcmp(c->instances[i].name, n) == 0) return &c->instances[i];
    }
    return nullptr;
}

static const Instance *chip_by_ty(const Chip *c, const char *t) {
    for (size_t i = 0; i < c->instances_len; ++i) {
        if (c->instances[i].ty && strcmp(c->instances[i].ty, t) == 0) return &c->instances[i];
    }
    return nullptr;
}

static const Supply *chip_supply(const Chip *c, const char *n) {
    for (size_t i = 0; i < c->supplies_len; ++i) {
        if (strcmp(c->supplies[i].name, n) == 0) return &c->supplies[i];
    }
    return nullptr;
}

static bool chip_confined(const Chip *c, const Instance *x) {
    if (!x->master || strcmp(x->master, "through") != 0) return false;
    if (!x->tables || strcmp(x->tables, "kernel") != 0) return false;
    if (!x->via) return false;
    const Instance *t = chip_inst(c, x->via);
    return t && t->translator;
}

static StrVec chip_all_needs(const Chip *c, const Instance *x) {
    StrVec s = {};
    for (size_t i = 0; i < x->needs.len; ++i) sv_push_uniq(&s, x->needs.items[i]);
    if (x->via) {
        const Instance *t = chip_inst(c, x->via);
        if (t) {
            for (size_t i = 0; i < t->needs.len; ++i) sv_push_uniq(&s, t->needs.items[i]);
        }
    }
    return s;
}

static const Instance *chip_claim(const Chip *c, const Block *b) {
    for (size_t i = 0; i < c->instances_len; ++i) {
        const Instance *x = &c->instances[i];
        if (x->size > 0 && x->base <= b->base && b->base + b->size <= x->base + x->size) return x;
    }
    return nullptr;
}

static const char *parent_of(const Node *d) {
    if (d->head.len >= 6 && strcmp(d->head.items[4], "under") == 0) return d->head.items[5];
    return nullptr;
}

static bool is_top_domain(const Node *d) {
    return d->head.len >= 5 && strcmp(d->head.items[4], "top") == 0;
}

static uint64_t fnv1a(const char *s) {
    uint64_t h = 0xcbf29ce484222325ULL;
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
        h = (h ^ (uint64_t)*p) * 0x100000001b3ULL;
    }
    return h;
}

// ---- Grants & Domain Ordering ----------------------------------------------

enum GrantKind : uint8_t {
    GK_NONE = 0,
    GK_OWN,
    GK_PORT,
    GK_MEMORY,
    GK_BUFFER,
    GK_RING,
    GK_CLIENT,
    GK_SERVER,
    GK_TRAP,
    GK_WINDOW,
    GK_RECEIVED,
    GK_CHILD,
};

typedef struct {
    uint32_t slot;
    enum GrantKind kind;
    bool own_spawn;
    char *target;
    uint64_t a;
    uint64_t b;
} GrantRec;

typedef struct {
    GrantRec *items;
    size_t len;
    size_t cap;
} GrantVec;

static void gv_push(GrantVec *v, GrantRec g) {
    if (v->len == v->cap) {
        v->cap = v->cap ? v->cap * 2 : 8;
        v->items = xrealloc(v->items, v->cap * sizeof(*v->items));
    }
    v->items[v->len++] = g;
}

static GrantVec *all_grants(const Chip *c) {
    GrantVec *all = xcalloc(c->domains.len ? c->domains.len : 1, sizeof(GrantVec));
    uint64_t va = 0x5'0000'0000ULL;
    for (size_t di = 0; di < c->domains.len; ++di) {
        const Node *d = &c->domains.items[di];
        uint32_t slot = 0;
        for (size_t ki = 0; ki < d->kids.len; ++ki) {
            const Node *g = &d->kids.items[ki];
            const char *f0 = g->head.items[0];
            if (strcmp(f0, "budget") == 0 || strcmp(f0, "image") == 0) continue;
            const char *kind = g->head.items[1];
            ++slot;
            GrantRec rec = { .slot = slot };
            if (strcmp(kind, "own") == 0) {
                rec.kind = GK_OWN;
                rec.own_spawn = (strcmp(g->head.items[2], "CanSpawn") == 0);
            } else if (strcmp(kind, "port") == 0) {
                rec.kind = GK_PORT;
                rec.target = xstrdup(g->head.items[2]);
            } else if (strcmp(kind, "memory") == 0) {
                rec.kind = GK_MEMORY;
                rec.a = must_num(g->head.items[3]);
            } else if (strcmp(kind, "buffer") == 0) {
                uint64_t w = must_num(g->head.items[2]);
                rec.kind = GK_BUFFER;
                rec.a = w;
                rec.b = va;
                uint64_t step = w * 4;
                if (step < 0x1000'0000ULL) step = 0x1000'0000ULL;
                va += step;
            } else if (strcmp(kind, "ring") == 0) {
                uint64_t n = must_num(g->head.items[3]);
                rec.kind = GK_RING;
                rec.a = n;
                rec.b = va;
                va += 0x1000'0000ULL;
            } else if (strcmp(kind, "endpoint") == 0) {
                rec.kind = GK_CLIENT;
                rec.target = xstrdup(g->head.items[2]);
            } else if (strcmp(kind, "server") == 0) {
                rec.kind = GK_SERVER;
                rec.target = xstrdup(g->head.items[2]);
            } else if (strcmp(kind, "trap") == 0) {
                rec.kind = GK_TRAP;
                rec.a = must_num(g->head.items[2]);
            } else if (strcmp(kind, "window") == 0) {
                rec.kind = GK_WINDOW;
                rec.a = va;
                va += 0x1000'0000ULL;
            } else if (strcmp(kind, "received") == 0) {
                rec.kind = GK_RECEIVED;
                rec.target = xstrdup(g->head.items[2]);
            } else if (strcmp(kind, "seq") == 0 || strcmp(kind, "value") == 0) {
                rec.kind = GK_NONE;
            } else {
                fprintf(stderr, "machc: unknown grant: %s\n", kind);
                exit(2);
            }
            gv_push(&all[di], rec);
        }
        for (size_t ci = 0; ci < c->domains.len; ++ci) {
            const char *p = parent_of(&c->domains.items[ci]);
            if (p && strcmp(p, d->head.items[1]) == 0) {
                ++slot;
                gv_push(&all[di], (GrantRec){
                                      .slot = slot,
                                      .kind = GK_CHILD,
                                      .target = xstrdup(c->domains.items[ci].head.items[1]),
                                  });
            }
        }
    }
    return all;
}

static StrVec endpoint_names(const Chip *c) {
    StrVec names = {};
    GrantVec *all = all_grants(c);
    for (size_t di = 0; di < c->domains.len; ++di) {
        for (size_t gi = 0; gi < all[di].len; ++gi) {
            GrantRec *g = &all[di].items[gi];
            if (g->kind == GK_CLIENT || g->kind == GK_SERVER) {
                sv_push_uniq(&names, g->target);
            }
        }
    }
    if (names.len > 1) qsort(names.items, names.len, sizeof(char *), cmp_str_ptr);
    xfree(all);
    return names;
}

static size_t *domain_order(const Chip *c, size_t *out_len) {
    size_t *order = xcalloc(c->domains.len ? c->domains.len : 1, sizeof(size_t));
    // Two domains of one name would each claim the same children: place each once.
    bool *placed = xcalloc(c->domains.len ? c->domains.len : 1, sizeof(bool));
    size_t n = 0;
    for (size_t i = 0; i < c->domains.len; ++i) {
        if (!parent_of(&c->domains.items[i])) {
            order[n++] = i;
            placed[i] = true;
        }
    }
    for (size_t i = 0; i < n; ++i) {
        const char *name = c->domains.items[order[i]].head.items[1];
        for (size_t j = 0; j < c->domains.len; ++j) {
            const char *p = parent_of(&c->domains.items[j]);
            if (p && !placed[j] && strcmp(p, name) == 0) {
                order[n++] = j;
                placed[j] = true;
            }
        }
    }
    xfree(placed);
    *out_len = n;
    return order;
}

// ---- Checks ----------------------------------------------------------------

static int cmp_block(const void *a, const void *b) {
    const Block *ba = (const Block *)a;
    const Block *bb = (const Block *)b;
    if (ba->base != bb->base) return ba->base < bb->base ? -1 : 1;
    if (ba->size != bb->size) return ba->size < bb->size ? -1 : 1;
    return 0;
}

static bool has_grant_target(const Node *d, const char *kind, const char *target) {
    for (size_t i = 0; i < d->kids.len; ++i) {
        const StrVec *h = &d->kids.items[i].head;
        if (h->len >= 3 && strcmp(h->items[1], kind) == 0 && strcmp(h->items[2], target) == 0) {
            return true;
        }
    }
    return false;
}

static void check_calls(const Chip *c, StrVec *errs) {
    StrVec eps = endpoint_names(c);
    size_t nd = c->domains.len;
    bool *adj = xcalloc((nd ? nd : 1) * (nd ? nd : 1), sizeof(bool));

    for (size_t ei = 0; ei < eps.len; ++ei) {
        const char *p = eps.items[ei];
        StrVec servers = {};
        size_t server_idx = 0;
        StrVec clients = {};
        for (size_t di = 0; di < nd; ++di) {
            if (has_grant_target(&c->domains.items[di], "server", p)) {
                sv_push(&servers, c->domains.items[di].head.items[1]);
                server_idx = di;
            }
            if (has_grant_target(&c->domains.items[di], "endpoint", p)) {
                sv_push(&clients, c->domains.items[di].head.items[1]);
            }
        }
        if (servers.len == 0) {
            sv_push(errs, xasprintf("endpoint %s has no server", p));
        } else if (servers.len > 1) {
            char *joined = sv_join(&servers, 0, " and ");
            sv_push(errs, xasprintf("endpoint %s has two servers: %s", p, joined));
            xfree(joined);
        } else {
            if (clients.len == 0) sv_push(errs, xasprintf("endpoint %s has no client", p));
            for (size_t di = 0; di < nd; ++di) {
                if (!has_grant_target(&c->domains.items[di], "endpoint", p)) continue;
                if (di == server_idx) {
                    sv_push(errs, xasprintf("%s would call itself through %s", c->domains.items[di].head.items[1], p));
                }
                adj[di * nd + server_idx] = true;
            }
        }
    }

    for (size_t start = 0; start < nd; ++start) {
        bool *seen = xcalloc(nd ? nd : 1, sizeof(bool));
        // Every domain is expanded at most once and pushes at most nd, after nd to begin.
        size_t *stack = xcalloc(nd * nd + nd + 1, sizeof(size_t));
        size_t sp = 0;
        for (size_t j = 0; j < nd; ++j) {
            if (adj[start * nd + j]) stack[sp++] = j;
        }
        while (sp > 0) {
            size_t d = stack[--sp];
            if (d == start && !adj[start * nd + start]) {
                sv_push(errs, xasprintf("calls go round through %s", c->domains.items[start].head.items[1]));
                break;
            }
            if (!seen[d]) {
                seen[d] = true;
                for (size_t j = 0; j < nd; ++j) {
                    if (adj[d * nd + j]) stack[sp++] = j;
                }
            }
        }
        xfree(seen);
        xfree(stack);
    }
    xfree(adj);

    StrVec fns = {};
    for (size_t di = 0; di < nd; ++di) {
        const Node *d = &c->domains.items[di];
        for (size_t ki = 0; ki < d->kids.len; ++ki) {
            const StrVec *h = &d->kids.items[ki].head;
            if (h->len >= 3 && strcmp(h->items[1], "trap") == 0) {
                if (sv_contains(&fns, h->items[2])) {
                    sv_push(errs, xasprintf("trap %s is held twice", h->items[2]));
                } else {
                    sv_push(&fns, xstrdup(h->items[2]));
                }
            }
        }
    }
}

static StrVec supply_edges(const Chip *c, const Supply *s) {
    StrVec v = {};
    for (size_t i = 0; i < s->under.len; ++i) sv_push(&v, xstrdup(s->under.items[i]));
    for (size_t i = 0; i < s->through.len; ++i) {
        const Instance *inst = chip_inst(c, s->through.items[i]);
        if (inst) {
            for (size_t j = 0; j < inst->needs.len; ++j) sv_push(&v, xstrdup(inst->needs.items[j]));
        }
    }
    return v;
}

static void walk_supply(const Chip *c, const char *n, StrVec *path, StrVec *errs) {
    if (sv_contains(path, n)) {
        if (path->len > 0 && strcmp(path->items[0], n) == 0) {
            char *joined = sv_join(path, 0, " -> ");
            char *msg = xasprintf("supply cycle: %s -> %s", joined, n);
            xfree(joined);
            if (!sv_contains(errs, msg)) sv_push(errs, msg);
            else xfree(msg);
        }
        return;
    }
    const Supply *s = chip_supply(c, n);
    if (!s) return;
    sv_push(path, xstrdup(s->name));
    StrVec e = supply_edges(c, s);
    for (size_t i = 0; i < e.len; ++i) {
        const Supply *t = chip_supply(c, e.items[i]);
        if (t) walk_supply(c, t->name, path, errs);
    }
    --path->len;
}

static const Class *find_class(const Chip *c, const Class *global_classes, size_t nglobal, const char *name) {
    for (size_t i = 0; i < nglobal; ++i) {
        if (strcmp(global_classes[i].name, name) == 0) return &global_classes[i];
    }
    for (size_t i = 0; i < c->classes_len; ++i) {
        if (strcmp(c->classes[i].name, name) == 0) return &c->classes[i];
    }
    return nullptr;
}

static const ChipSpec *chip_spec_named(const char *name) {
    for (size_t i = 0; name && i < VALANCE_CHIPS_LEN; ++i) {
        if (strcmp(name, VALANCE_CHIPS[i].name) == 0) return &VALANCE_CHIPS[i];
    }
    return nullptr;
}

// `expect` is the runtime/manifest/chips.h entry this description must agree with,
// in both name and ISA, or nullptr for a description the table doesn't cover.
static StrVec check_chip(const Chip *c, const ChipSpec *expect, const Class *classes, size_t nclasses) {
    StrVec errs = {};

    if (expect) {
        if (!c->name || strcmp(c->name, expect->name) != 0) {
            sv_push(&errs, xasprintf("machine '%s' does not match chips.h ('%s')", c->name ? c->name : "(none)",
                                     expect->name));
        }
        const char *isa = chip_isa_name(expect->elf_machine);
        if (!isa) {
            sv_push(&errs, xasprintf("chips.h gives '%s' an architecture with no isa name (e_machine %u)",
                                     expect->name, (unsigned)expect->elf_machine));
        } else if (!c->isa || strcmp(c->isa, isa) != 0) {
            sv_push(&errs, xasprintf("isa '%s' does not match chips.h ('%s')", c->isa ? c->isa : "(none)", isa));
        }
    }

    // Overlapping windows
    size_t nall = c->blocks_len;
    for (size_t i = 0; i < c->instances_len; ++i) {
        if (c->instances[i].size > 0 && !c->instances[i].within) ++nall;
    }
    Block *all = xcalloc(nall ? nall : 1, sizeof(Block));
    size_t ai = 0;
    for (size_t i = 0; i < c->blocks_len; ++i) all[ai++] = c->blocks[i];
    for (size_t i = 0; i < c->instances_len; ++i) {
        if (c->instances[i].size > 0 && !c->instances[i].within) {
            all[ai++] = (Block){ c->instances[i].name, c->instances[i].base, c->instances[i].size };
        }
    }
    qsort(all, nall, sizeof(Block), cmp_block);
    for (size_t i = 0; i < nall; ++i) {
        const Block *a = &all[i];
        for (size_t j = i + 1; j < nall; ++j) {
            const Block *b = &all[j];
            if (b->base >= a->base + a->size) break;
            if (a->base == b->base && a->size == b->size) continue;
            bool nested = false;
            for (size_t k = 0; k < c->nests_len; ++k) {
                if ((strcmp(c->nests[k].a, a->name) == 0 && strcmp(c->nests[k].b, b->name) == 0) ||
                    (strcmp(c->nests[k].a, b->name) == 0 && strcmp(c->nests[k].b, a->name) == 0)) {
                    nested = true;
                    break;
                }
            }
            if (nested) continue;
            const Instance *ia = chip_inst(c, a->name);
            const Instance *ib = chip_inst(c, b->name);
            bool inside_ab = ia && ia->group && b->base >= a->base && b->base + b->size <= a->base + a->size;
            bool inside_ba = ib && ib->group && a->base >= b->base && a->base + a->size <= b->base + b->size;
            if (inside_ab || inside_ba) continue;
            sv_push(&errs, xasprintf("windows overlap: %s and %s", a->name, b->name));
        }
    }
    xfree(all);

    if (c->complete) {
        for (size_t i = 0; i < c->blocks_len; ++i) {
            if (!chip_claim(c, &c->blocks[i])) {
                bool uncl = false;
                for (size_t j = 0; j < c->unclaimed_len; ++j) {
                    if (strcmp(c->unclaimed[j].name, c->blocks[i].name) == 0) {
                        uncl = true;
                        break;
                    }
                }
                if (!uncl) sv_push(&errs, xasprintf("block %s isn't claimed", c->blocks[i].name));
            }
        }
        for (size_t i = 0; i < c->unclaimed_len; ++i) {
            const Block *b = nullptr;
            for (size_t j = 0; j < c->blocks_len; ++j) {
                if (strcmp(c->blocks[j].name, c->unclaimed[i].name) == 0) {
                    b = &c->blocks[j];
                    break;
                }
            }
            if (!b) {
                sv_push(&errs, xasprintf("unclaimed %s: no such block", c->unclaimed[i].name));
            } else {
                const Instance *cl = chip_claim(c, b);
                if (cl) sv_push(&errs, xasprintf("unclaimed %s: %s claims it", c->unclaimed[i].name, cl->name));
            }
            if (c->unclaimed[i].why[0] == '\0') {
                sv_push(&errs, xasprintf("unclaimed %s: no reason", c->unclaimed[i].name));
            }
        }
        for (size_t i = 0; i < c->instances_len; ++i) {
            const Instance *x = &c->instances[i];
            if (x->size == 0) continue;
            if (!x->source) sv_push(&errs, xasprintf("instance %s has no source", x->name));
            if (!x->has_lines) sv_push(&errs, xasprintf("instance %s doesn't say its lines", x->name));
        }
        for (size_t i = 0; i < c->instances_len; ++i) {
            const Instance *x = &c->instances[i];
            if (x->domain) {
                bool found = false;
                for (size_t j = 0; j < c->domains.len; ++j) {
                    if (strcmp(c->domains.items[j].head.items[1], x->domain) == 0) {
                        found = true;
                        break;
                    }
                }
                if (!found) sv_push(&errs, xasprintf("instance %s: no domain %s", x->name, x->domain));
            }
        }
        for (size_t i = 0; i < c->domains.len; ++i) {
            const Node *d = &c->domains.items[i];
            const Node *budget = nullptr;
            bool has_image = false;
            bool has_own = false;
            for (size_t j = 0; j < d->kids.len; ++j) {
                const Node *k = &d->kids.items[j];
                if (strcmp(k->head.items[0], "budget") == 0) budget = k;
                if (strcmp(k->head.items[0], "image") == 0) has_image = true;
                if (k->head.len >= 2 && strcmp(k->head.items[1], "own") == 0) has_own = true;
            }
            if (!budget) sv_push(&errs, xasprintf("domain %s has no budget", d->head.items[1]));
            if (!has_image) sv_push(&errs, xasprintf("domain %s has no image", d->head.items[1]));
            if (budget && must_num(budget->head.items[1]) > 0 && !has_own) {
                sv_push(&errs, xasprintf("domain %s has a budget and no Own", d->head.items[1]));
            }
        }
        check_calls(c, &errs);
    }

    // Interrupt lines: one owner each
    for (size_t i = 0; i < c->instances_len; ++i) {
        const Instance *x = &c->instances[i];
        for (size_t li = 0; li < x->lines_len; ++li) {
            uint64_t l = x->lines[li];
            bool dup = false;
            const char *other = nullptr;
            for (size_t lj = 0; lj < li; ++lj) {
                if (x->lines[lj] == l) {
                    dup = true;
                    other = x->name;
                    break;
                }
            }
            if (!dup) {
                for (size_t pi = 0; pi < i && !dup; ++pi) {
                    const Instance *y = &c->instances[pi];
                    for (size_t lj = 0; lj < y->lines_len; ++lj) {
                        if (y->lines[lj] == l) {
                            dup = true;
                            other = y->name;
                            break;
                        }
                    }
                }
            }
            if (dup) sv_push(&errs, xasprintf("line %" PRIu64 ": %s and %s", l, other, x->name));
        }
    }

    // Streams: must be through translator, unique per translator
    for (size_t i = 0; i < c->instances_len; ++i) {
        const Instance *x = &c->instances[i];
        if (x->streams_len > 0 && (!x->master || strcmp(x->master, "through") != 0)) {
            sv_push(&errs, xasprintf("instance %s: streams, but not through a translator", x->name));
        }
        const char *xv = x->via ? x->via : "";
        for (size_t si = 0; si < x->streams_len; ++si) {
            uint64_t s = x->streams[si];
            bool dup = false;
            const char *other = nullptr;
            for (size_t sj = 0; sj < si; ++sj) {
                if (x->streams[sj] == s) {
                    dup = true;
                    other = x->name;
                    break;
                }
            }
            if (!dup) {
                for (size_t pi = 0; pi < i && !dup; ++pi) {
                    const Instance *y = &c->instances[pi];
                    const char *yv = y->via ? y->via : "";
                    if (strcmp(xv, yv) != 0) continue;
                    for (size_t sj = 0; sj < y->streams_len; ++sj) {
                        if (y->streams[sj] == s) {
                            dup = true;
                            other = y->name;
                            break;
                        }
                    }
                }
            }
            if (dup) sv_push(&errs, xasprintf("stream %" PRIu64 ": %s and %s", s, other, x->name));
        }
    }

    // Page split across domains
    for (size_t i = 0; i < c->instances_len; ++i) {
        const Instance *x = &c->instances[i];
        if (x->size == 0 || !x->domain) continue;
        uint64_t a = x->base / PAGE;
        uint64_t b = (x->base + x->size - 1) / PAGE;
        for (size_t j = 0; j < i; ++j) {
            const Instance *y = &c->instances[j];
            if (y->size == 0 || !y->domain) continue;
            if (strcmp(x->domain, y->domain) == 0) continue;
            uint64_t c0 = y->base / PAGE;
            uint64_t e0 = (y->base + y->size - 1) / PAGE;
            if (a <= e0 && c0 <= b) {
                uint64_t p = a > c0 ? a : c0;
                sv_push(&errs, xasprintf("page 0x%" PRIx64 " is split across domains: %s, %s", p * PAGE, y->name, x->name));
            }
        }
    }

    // Per-instance checks
    for (size_t i = 0; i < c->instances_len; ++i) {
        const Instance *x = &c->instances[i];
        char *at = xasprintf("line %zu: %s", x->line, x->name);
        if (x->cls) {
            const Class *k = find_class(c, classes, nclasses, x->cls);
            if (!k) {
                sv_push(&errs, xasprintf("%s: no class %s", at, x->cls));
            } else {
                for (size_t r = 0; r < k->regs_len; ++r) {
                    if (k->regs[r].off + 4 > x->size) {
                        sv_push(&errs, xasprintf("%s: register %s at 0x%" PRIx64 " is outside the window", at, k->regs[r].name, k->regs[r].off));
                    }
                }
                bool unconfined = x->master && !chip_confined(c, x);
                if (unconfined && x->sees.len > 0 && k->quiets_len == 0) {
                    sv_push(&errs, xasprintf("%s: an unconfined Master whose class has no quiet proof could never give memory back", at));
                }
                if (k->params_trait) {
                    for (size_t p = 0; p < k->params_len; ++p) {
                        if (!sv_contains(&x->param_names, k->params[p].name)) {
                            sv_push(&errs, xasprintf("%s: %s needs param %s", at, k->params_trait, k->params[p].name));
                        }
                    }
                }
            }
        }
        for (size_t ni = 0; ni < x->needs.len; ++ni) {
            if (!chip_supply(c, x->needs.items[ni])) {
                sv_push(&errs, xasprintf("%s: no supply %s", at, x->needs.items[ni]));
            }
        }
        if ((x->sees.len > 0 || x->snoops) && !x->observed) {
            sv_push(&errs, xasprintf("%s: coherence with no source: say what it was observed from (rule 11)", at));
        }
        if (x->master && (strcmp(x->master, "through") == 0 || strcmp(x->master, "bypass") == 0)) {
            if (!x->via) {
                sv_push(&errs, xasprintf("%s: a Master through nothing", at));
            } else {
                const Instance *t = chip_inst(c, x->via);
                if (!t) {
                    sv_push(&errs, xasprintf("%s: no translator %s", at, x->via));
                } else {
                    if (!t->translator) sv_push(&errs, xasprintf("%s: %s isn't a translator", at, x->via));
                    if (t->needs.len == 0) sv_push(&errs, xasprintf("%s: translator %s states no supply", at, x->via));
                }
            }
        }
        StrVec an = chip_all_needs(c, x);
        if (an.len > c->parents_limit) {
            sv_push(&errs, xasprintf("%s: %zu supplies, over the limit of %zu", at, an.len, c->parents_limit));
        }
        if (x->within) {
            const Instance *p = chip_inst(c, x->within);
            if (!p) {
                sv_push(&errs, xasprintf("%s: no group %s", at, x->within));
            } else {
                if (x->base < p->base || x->base + x->size > p->base + p->size) {
                    sv_push(&errs, xasprintf("%s: outside its group %s", at, x->within));
                }
                bool same_dom = (!x->domain && !p->domain) || (x->domain && p->domain && strcmp(x->domain, p->domain) == 0);
                if (!same_dom) sv_push(&errs, xasprintf("%s: not in its group's domain", at));
            }
        }
        xfree(at);
    }

    // Supplies
    for (size_t i = 0; i < c->supplies_len; ++i) {
        const Supply *s = &c->supplies[i];
        for (size_t j = 0; j < s->through.len; ++j) {
            if (!chip_inst(c, s->through.items[j])) {
                sv_push(&errs, xasprintf("line %zu: %s goes through nothing called %s", s->line, s->name, s->through.items[j]));
            }
        }
        for (size_t j = 0; j < s->under.len; ++j) {
            if (!chip_supply(c, s->under.items[j])) {
                sv_push(&errs, xasprintf("line %zu: %s: no supply %s", s->line, s->name, s->under.items[j]));
            }
        }
        if (!s->root && !s->by) {
            sv_push(&errs, xasprintf("line %zu: %s has no provider and isn't a root", s->line, s->name));
        }
        StrVec e = supply_edges(c, s);
        if (!s->root && e.len == 0) {
            sv_push(&errs, xasprintf("line %zu: %s rests on nothing: no root reaches it", s->line, s->name));
        }
        StrVec path = {};
        walk_supply(c, s->name, &path, &errs);
    }

    // Timers
    bool stops = false, keeps = false;
    for (size_t i = 0; i < c->timers.len; ++i) {
        StrVec f = split_ws(c->timers.items[i]);
        if (f.len >= 2 && strcmp(f.items[1], "stops-in") == 0) stops = true;
        if (f.len >= 2 && strncmp(f.items[1], "always-on", 9) == 0) keeps = true;
    }
    if (stops && !keeps) {
        sv_push(&errs, xstrdup("a timer stops in an idle state and no timer is always on"));
    }

    // Domain tree
    if (c->domains.len > 0) {
        size_t tops = 0;
        for (size_t i = 0; i < c->domains.len; ++i) {
            if (is_top_domain(&c->domains.items[i])) ++tops;
        }
        if (tops != 1) {
            sv_push(&errs, xasprintf("there must be one top domain, and there are %zu", tops));
        }
        for (size_t i = 0; i < c->domains.len; ++i) {
            const Node *d = &c->domains.items[i];
            const char *p = parent_of(d);
            if (!p) {
                if (!is_top_domain(d)) sv_push(&errs, xasprintf("line %zu: domain %s has no parent", d->line, d->head.items[1]));
                continue;
            }
            const Node *up = nullptr;
            for (size_t j = 0; j < c->domains.len; ++j) {
                if (strcmp(c->domains.items[j].head.items[1], p) == 0) {
                    up = &c->domains.items[j];
                    break;
                }
            }
            if (!up) {
                sv_push(&errs, xasprintf("line %zu: %s is under %s, which isn't a domain", d->line, d->head.items[1], p));
                continue;
            }
            bool spawns = has_grant_target(up, "own", "CanSpawn");
            if (!spawns) {
                sv_push(&errs, xasprintf("line %zu: %s can't restart %s: it has no Own<CanSpawn>", d->line, p, d->head.items[1]));
            }
            const Node *at = d;
            size_t depth = 0;
            while (true) {
                const char *ap = parent_of(at);
                if (!ap) break;
                const Node *next_up = nullptr;
                for (size_t j = 0; j < c->domains.len; ++j) {
                    if (strcmp(c->domains.items[j].head.items[1], ap) == 0) {
                        next_up = &c->domains.items[j];
                        break;
                    }
                }
                if (!next_up) break;
                ++depth;
                if (strcmp(next_up->head.items[1], d->head.items[1]) == 0) {
                    sv_push(&errs, xasprintf("line %zu: %s is its own ancestor", d->line, d->head.items[1]));
                    break;
                }
                if (depth > MAX_DEPTH) {
                    sv_push(&errs, xasprintf("line %zu: %s is more than %zu deep", d->line, d->head.items[1], MAX_DEPTH));
                    break;
                }
                at = next_up;
            }
        }
    }

    // Port grants
    for (size_t i = 0; i < c->domains.len; ++i) {
        const Node *d = &c->domains.items[i];
        for (size_t j = 0; j < d->kids.len; ++j) {
            const Node *g = &d->kids.items[j];
            if (g->head.len < 3 || strcmp(g->head.items[1], "port") != 0) continue;
            const Instance *inst = chip_by_ty(c, g->head.items[2]);
            if (!inst) {
                sv_push(&errs, xasprintf("line %zu: a port on no instance: %s", g->line, g->head.items[2]));
            } else if (!inst->domain || strcmp(inst->domain, d->head.items[1]) != 0) {
                sv_push(&errs, xasprintf("line %zu: %s is granted to %s but placed in %s",
                                         g->line, g->head.items[2], d->head.items[1],
                                         inst->domain ? inst->domain : "None"));
            }
        }
    }

    return errs;
}

// ---- Placing ---------------------------------------------------------------

static void place(Chip *c) {
    uint64_t va = 0x4'0000'0000ULL;
    uint32_t id = c->id_base;
    for (size_t i = 0; i < c->instances_len; ++i) {
        if (c->instances[i].ty && !c->instances[i].within) {
            c->instances[i].va = va;
            c->instances[i].id = ++id;
            uint64_t sz = c->instances[i].size > PAGE ? c->instances[i].size : PAGE;
            va += (sz + PAGE - 1) & ~(PAGE - 1);
        }
    }
    for (size_t i = 0; i < c->instances_len; ++i) {
        if (c->instances[i].ty && c->instances[i].within) {
            const Instance *g = chip_inst(c, c->instances[i].within);
            if (g) {
                c->instances[i].va = g->va + (c->instances[i].base - g->base);
                c->instances[i].id = ++id;
            }
        }
    }
}

// ---- Report & C23 Manifest Emitter -----------------------------------------

static size_t supply_depth_report(const Chip *c, const Supply *s) {
    StrVec e = supply_edges(c, s);
    size_t m = 0;
    for (size_t i = 0; i < e.len; ++i) {
        const Supply *t = chip_supply(c, e.items[i]);
        if (t) {
            size_t d = supply_depth_report(c, t) + 1;
            if (d > m) m = d;
        }
    }
    return m;
}

static char *emit_report(const Chip *c) {
    StrBuf o = {};
    sb_printf(&o, "# %s: generated report\n\n", c->name);
    size_t claimed = 0;
    for (size_t i = 0; i < c->blocks_len; ++i) {
        if (chip_claim(c, &c->blocks[i])) ++claimed;
    }
    sb_printf(&o, "## Coverage\n\n%zu of %zu blocks claimed, by %zu instances.\n\n", claimed, c->blocks_len, c->instances_len);
    sb_printf(&o, "## Confinement (rule 9)\n\n| Master | Confined |\n|---|---|\n");
    for (size_t i = 0; i < c->instances_len; ++i) {
        if (!c->instances[i].master) continue;
        sb_printf(&o, "| %s | %s |\n", c->instances[i].name, chip_confined(c, &c->instances[i]) ? "yes" : "**no**");
    }
    sb_printf(&o, "\n## Supply\n\n| Supply | Kind | Provider | Depth |\n|---|---|---|---|\n");
    for (size_t i = 0; i < c->supplies_len; ++i) {
        const Supply *s = &c->supplies[i];
        sb_printf(&o, "| %s | %s | %s | %zu |\n", s->name, s->kind, s->by ? s->by : "root", supply_depth_report(c, s));
    }
    return o.data;
}

static size_t index_domain(const Chip *c, const size_t *order, size_t norder, const char *name) {
    for (size_t i = 0; i < norder; ++i) {
        if (strcmp(c->domains.items[order[i]].head.items[1], name) == 0) return i;
    }
    fprintf(stderr, "machc: no domain %s\n", name);
    exit(2);
}

static size_t index_inst(const Chip *c, const char *name) {
    for (size_t i = 0; i < c->instances_len; ++i) {
        if (strcmp(c->instances[i].name, name) == 0) return i;
    }
    fprintf(stderr, "machc: no instance %s\n", name);
    exit(2);
}

static size_t index_by_ty(const Chip *c, const char *ty) {
    for (size_t i = 0; i < c->instances_len; ++i) {
        if (c->instances[i].ty && strcmp(c->instances[i].ty, ty) == 0) return i;
    }
    fprintf(stderr, "machc: no type %s\n", ty);
    exit(2);
}

static size_t index_sup(const Chip *c, const char *name) {
    for (size_t i = 0; i < c->supplies_len; ++i) {
        if (strcmp(c->supplies[i].name, name) == 0) return i;
    }
    fprintf(stderr, "machc: no supply %s\n", name);
    exit(2);
}

static char *emit_manifest_c(const Chip *c) {
    StrBuf o = {};
    sb_printf(&o, "// Generated by machc from machine/%s.mach. Do not edit.\n", c->name);
    sb_puts(&o, "#include \"manifest.h\"\n\n");

    size_t norder = 0;
    size_t *order = domain_order(c, &norder);

    // Supply sub-arrays
    for (size_t i = 0; i < c->supplies_len; ++i) {
        const Supply *s = &c->supplies[i];
        if (s->under.len > 0) {
            sb_printf(&o, "static const uint16_t SUP_UNDER_%zu[] = {", i);
            for (size_t j = 0; j < s->under.len; ++j) {
                sb_printf(&o, "%s%zu", j ? ", " : "", index_sup(c, s->under.items[j]));
            }
            sb_puts(&o, "};\n");
        }
        if (s->through.len > 0) {
            sb_printf(&o, "static const uint16_t SUP_THROUGH_%zu[] = {", i);
            for (size_t j = 0; j < s->through.len; ++j) {
                sb_printf(&o, "%s%zu", j ? ", " : "", index_inst(c, s->through.items[j]));
            }
            sb_puts(&o, "};\n");
        }
    }

    // Instance sub-arrays
    for (size_t i = 0; i < c->instances_len; ++i) {
        const Instance *x = &c->instances[i];
        if (x->needs.len > 0) {
            sb_printf(&o, "static const uint16_t INST_NEEDS_%zu[] = {", i);
            for (size_t j = 0; j < x->needs.len; ++j) {
                sb_printf(&o, "%s%zu", j ? ", " : "", index_sup(c, x->needs.items[j]));
            }
            sb_puts(&o, "};\n");
        }
        if (x->lines_len > 0) {
            sb_printf(&o, "static const uint32_t INST_LINES_%zu[] = {", i);
            for (size_t j = 0; j < x->lines_len; ++j) {
                sb_printf(&o, "%s%" PRIu64 "u", j ? ", " : "", x->lines[j]);
            }
            sb_puts(&o, "};\n");
        }
        if (x->streams_len > 0) {
            sb_printf(&o, "static const uint32_t INST_STREAMS_%zu[] = {", i);
            for (size_t j = 0; j < x->streams_len; ++j) {
                sb_printf(&o, "%s%" PRIu64 "u", j ? ", " : "", x->streams[j]);
            }
            sb_puts(&o, "};\n");
        }
    }

    // Domains
    if (norder > 0) {
        sb_puts(&o, "static const ManDomain MAN_DOMAINS[] = {\n");
        for (size_t i = 0; i < norder; ++i) {
            const Node *d = &c->domains.items[order[i]];
            uint64_t budget = 0;
            const char *image = nullptr;
            for (size_t k = 0; k < d->kids.len; ++k) {
                const Node *kid = &d->kids.items[k];
                if (strcmp(kid->head.items[0], "budget") == 0) budget = must_num(kid->head.items[1]);
                if (strcmp(kid->head.items[0], "image") == 0 && strcmp(kid->head.items[1], "pending") != 0) {
                    image = kid->head.items[1];
                }
            }
            const char *p = parent_of(d);
            sb_printf(&o, "    { .name = \"%s\", .parent = ", d->head.items[1]);
            if (p) sb_printf(&o, "%zu", index_domain(c, order, norder, p));
            else sb_puts(&o, "MAN_NONE");
            sb_printf(&o, ", .budget = %" PRIu64 "u, .image = ", budget);
            if (image) sb_printf(&o, "\"%s\"", image);
            else sb_puts(&o, "nullptr");
            sb_puts(&o, " },\n");
        }
        sb_puts(&o, "};\n");
    }

    // Supplies
    if (c->supplies_len > 0) {
        sb_puts(&o, "static const ManSupply MAN_SUPPLIES[] = {\n");
        for (size_t i = 0; i < c->supplies_len; ++i) {
            const Supply *s = &c->supplies[i];
            const char *kind = strcmp(s->kind, "power") == 0   ? "MAN_KIND_POWER"
                               : strcmp(s->kind, "clock") == 0 ? "MAN_KIND_CLOCK"
                                                               : "MAN_KIND_RESET";
            sb_printf(&o, "    { .name = \"%s\", .kind = %s, .by = ", s->name, kind);
            if (!s->root && s->by) sb_printf(&o, "%zu", index_domain(c, order, norder, s->by));
            else sb_puts(&o, "MAN_NONE");
            if (s->under.len > 0) sb_printf(&o, ", .under = SUP_UNDER_%zu, .under_len = %zu", i, s->under.len);
            else sb_puts(&o, ", .under = nullptr, .under_len = 0");
            if (s->through.len > 0) sb_printf(&o, ", .through = SUP_THROUGH_%zu, .through_len = %zu", i, s->through.len);
            else sb_puts(&o, ", .through = nullptr, .through_len = 0");
            sb_puts(&o, " },\n");
        }
        sb_puts(&o, "};\n");
    }

    // Instances
    if (c->instances_len > 0) {
        sb_puts(&o, "static const ManInstance MAN_INSTANCES[] = {\n");
        for (size_t i = 0; i < c->instances_len; ++i) {
            const Instance *x = &c->instances[i];
            sb_printf(&o, "    { .name = \"%s\", .domain = ", x->name);
            if (x->domain) sb_printf(&o, "%zu", index_domain(c, order, norder, x->domain));
            else sb_puts(&o, "MAN_NONE");
            sb_printf(&o, ", .base = 0x%" PRIx64 "ULL, .size = 0x%" PRIx64 "ULL", x->base, x->size);
            if (x->needs.len > 0) sb_printf(&o, ", .needs = INST_NEEDS_%zu, .needs_len = %zu", i, x->needs.len);
            else sb_puts(&o, ", .needs = nullptr, .needs_len = 0");
            if (x->lines_len > 0) sb_printf(&o, ", .lines = INST_LINES_%zu, .lines_len = %zu", i, x->lines_len);
            else sb_puts(&o, ", .lines = nullptr, .lines_len = 0");
            if (x->streams_len > 0) sb_printf(&o, ", .streams = INST_STREAMS_%zu, .streams_len = %zu", i, x->streams_len);
            else sb_puts(&o, ", .streams = nullptr, .streams_len = 0");
            sb_puts(&o, ", .via = ");
            if (x->via) sb_printf(&o, "%zu", index_inst(c, x->via));
            else sb_puts(&o, "MAN_NONE");
            sb_printf(&o, ", .translator = %s, .confined = %s },\n",
                      x->translator ? "true" : "false",
                      chip_confined(c, x) ? "true" : "false");
        }
        sb_puts(&o, "};\n");
    }

    // Endpoints
    StrVec eps = endpoint_names(c);
    if (eps.len > 0) {
        sb_puts(&o, "static const ManEndpoint MAN_ENDPOINTS[] = {\n");
        for (size_t i = 0; i < eps.len; ++i) {
            sb_printf(&o, "    { .name = \"%s\", .protocol = 0x%" PRIx64 "ULL },\n", eps.items[i], fnv1a(eps.items[i]));
        }
        sb_puts(&o, "};\n");
    }

    // Grants
    GrantVec *all = all_grants(c);
    size_t ngrants = 0;
    for (size_t di = 0; di < c->domains.len; ++di) {
        for (size_t gi = 0; gi < all[di].len; ++gi) {
            if (all[di].items[gi].kind != GK_NONE) ++ngrants;
        }
    }
    if (ngrants > 0) {
        sb_puts(&o, "static const ManGrant MAN_GRANTS[] = {\n");
        for (size_t di = 0; di < c->domains.len; ++di) {
            size_t dom_i = index_domain(c, order, norder, c->domains.items[di].head.items[1]);
            for (size_t gi = 0; gi < all[di].len; ++gi) {
                const GrantRec *g = &all[di].items[gi];
                if (g->kind == GK_NONE) continue;
                sb_printf(&o, "    { .domain = %zu, .slot = %" PRIu32 "u, .what = ", dom_i, g->slot);
                switch (g->kind) {
                case GK_NONE: break;
                case GK_OWN: sb_printf(&o, "{ .kind = MAN_WHAT_OWN, .own = { .spawn = %s } }", g->own_spawn ? "true" : "false"); break;
                case GK_PORT: sb_printf(&o, "{ .kind = MAN_WHAT_PORT, .port = %zu }", index_by_ty(c, g->target)); break;
                case GK_MEMORY: sb_printf(&o, "{ .kind = MAN_WHAT_MEMORY, .memory = { .words = %" PRIu64 "ULL } }", g->a); break;
                case GK_BUFFER: sb_printf(&o, "{ .kind = MAN_WHAT_BUFFER, .buffer = { .words = %" PRIu64 "ULL, .va = 0x%" PRIx64 "ULL } }", g->a, g->b); break;
                case GK_RING: sb_printf(&o, "{ .kind = MAN_WHAT_RING, .ring = { .entries = %" PRIu64 "ULL, .va = 0x%" PRIx64 "ULL } }", g->a, g->b); break;
                case GK_CLIENT: {
                    size_t ei = 0;
                    while (ei < eps.len && strcmp(eps.items[ei], g->target) != 0) ++ei;
                    sb_printf(&o, "{ .kind = MAN_WHAT_CLIENT, .client = %zu }", ei);
                    break;
                }
                case GK_SERVER: {
                    size_t ei = 0;
                    while (ei < eps.len && strcmp(eps.items[ei], g->target) != 0) ++ei;
                    sb_printf(&o, "{ .kind = MAN_WHAT_SERVER, .server = %zu }", ei);
                    break;
                }
                case GK_TRAP: sb_printf(&o, "{ .kind = MAN_WHAT_TRAP, .trap = { .function = 0x%" PRIx64 "u } }", g->a); break;
                case GK_WINDOW: sb_printf(&o, "{ .kind = MAN_WHAT_WINDOW, .window = { .va = 0x%" PRIx64 "ULL } }", g->a); break;
                case GK_RECEIVED: sb_printf(&o, "{ .kind = MAN_WHAT_RECEIVED, .received = %zu }", index_by_ty(c, g->target)); break;
                case GK_CHILD: sb_printf(&o, "{ .kind = MAN_WHAT_CHILD, .child = %zu }", index_domain(c, order, norder, g->target)); break;
                }
                sb_puts(&o, " },\n");
            }
        }
        sb_puts(&o, "};\n");
    }
    xfree(all);
    xfree(order);

    sb_printf(&o, "\nconst Manifest MANIFEST = {\n    .chip = \"%s\",\n", c->name);
    if (norder > 0) sb_printf(&o, "    .domains = MAN_DOMAINS, .domains_len = %zu,\n", norder);
    else sb_puts(&o, "    .domains = nullptr, .domains_len = 0,\n");
    if (c->supplies_len > 0) sb_printf(&o, "    .supplies = MAN_SUPPLIES, .supplies_len = %zu,\n", c->supplies_len);
    else sb_puts(&o, "    .supplies = nullptr, .supplies_len = 0,\n");
    if (c->instances_len > 0) sb_printf(&o, "    .instances = MAN_INSTANCES, .instances_len = %zu,\n", c->instances_len);
    else sb_puts(&o, "    .instances = nullptr, .instances_len = 0,\n");
    if (eps.len > 0) sb_printf(&o, "    .endpoints = MAN_ENDPOINTS, .endpoints_len = %zu,\n", eps.len);
    else sb_puts(&o, "    .endpoints = nullptr, .endpoints_len = 0,\n");
    if (ngrants > 0) sb_printf(&o, "    .grants = MAN_GRANTS, .grants_len = %zu,\n", ngrants);
    else sb_puts(&o, "    .grants = nullptr, .grants_len = 0,\n");
    sb_puts(&o, "};\n");
    return o.data;
}

// ---- Driver ----------------------------------------------------------------

static NodeVec load_file(const char *path) {
    char *text = read_file_text(path, true);
    NodeVec parsed = parse_text(text);
    xfree(text);
    return expand_nodes(parsed);
}

static Class *load_classes(const char *dir, size_t *out_len) {
    char *p = xasprintf("%s/classes.mach", dir);
    NodeVec top = load_file(p);
    xfree(p);
    Class *cs = nullptr;
    size_t n = 0;
    for (size_t i = 0; i < top.len; ++i) {
        if (top.items[i].head.len > 0 && strcmp(top.items[i].head.items[0], "class") == 0) {
            cs = xrealloc(cs, (n + 1) * sizeof(*cs));
            cs[n++] = class_of(&top.items[i]);
        }
    }
    *out_len = n;
    return cs;
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: machc <machine-dir> <out-dir> | machc --check <file> <machine-dir>\n");
        return 2;
    }
    if (strcmp(argv[1], "--check") == 0) {
        if (argc < 4) return 2;
        size_t nclasses = 0;
        Class *classes = load_classes(argv[3], &nclasses);
        char *maps = xasprintf("%s/maps", argv[3]);
        NodeVec nodes = load_file(argv[2]);
        Chip c = read_chip(&nodes, maps);
        xfree(maps);
        place(&c);
        StrVec errs = check_chip(&c, chip_spec_named(c.name), classes, nclasses);
        for (size_t i = 0; i < errs.len; ++i) printf("%s\n", errs.items[i]);
        return errs.len == 0 ? 0 : 1;
    }

    const char *dir = argv[1];
    const char *out = argv[2];
    mkdir(out, 0755);
    size_t nclasses = 0;
    Class *classes = load_classes(dir, &nclasses);
    char *maps = xasprintf("%s/maps", dir);

    size_t bad = 0;
    for (size_t i = 0; i < VALANCE_CHIPS_LEN; ++i) {
        const char *name = VALANCE_CHIPS[i].name;
        char *path = xasprintf("%s/%s.mach", dir, name);
        NodeVec nodes = load_file(path);
        xfree(path);
        Chip c = read_chip(&nodes, maps);
        place(&c);
        StrVec errs = check_chip(&c, &VALANCE_CHIPS[i], classes, nclasses);
        for (size_t j = 0; j < errs.len; ++j) fprintf(stderr, "%s: %s\n", name, errs.items[j]);
        bad += errs.len;

        char *rep_path = xasprintf("%s/%s-report.md", out, name);
        char *rep = emit_report(&c);
        write_file_text(rep_path, rep);
        xfree(rep);
        xfree(rep_path);

        // A chip that isn't emitted must not leave an earlier run's manifest behind.
        char *man_path = xasprintf("%s/%s_manifest.c", out, name);
        if (c.complete && errs.len == 0) {
            char *man = emit_manifest_c(&c);
            write_file_text(man_path, man);
            xfree(man);
        } else {
            remove(man_path);
        }
        xfree(man_path);
    }
    xfree(maps);
    return bad == 0 ? 0 : 1;
}
