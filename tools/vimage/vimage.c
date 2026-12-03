// SPDX-License-Identifier: BSD-2-Clause
// vimage: ELF in, a bootimage bundle out, so the kernel needs no ELF parser.
//   vimage <chip> <out> name=program[:stack-bytes] ...
//   vimage --list <bundle>
#include "../../runtime/bootimage/write.h"
#include "../../runtime/manifest/chips.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static constexpr uint64_t DEFAULT_STACK = 64 * 1024;
static constexpr uint16_t ET_EXEC = 2;
static constexpr uint32_t PT_LOAD = 1;
static constexpr uint32_t PT_DYNAMIC = 2;
static constexpr uint32_t PT_INTERP = 3;
static constexpr uint32_t PT_TLS = 7;

static const char *bad_name(enum BiBad e) {
    switch (e) {
    case BI_OK: return "Ok";
    case BI_BAD_SHORT: return "Short";
    case BI_BAD_MAGIC: return "Magic";
    case BI_BAD_VERSION: return "Version";
    case BI_BAD_LENGTH: return "Length";
    case BI_BAD_RESERVED: return "Reserved";
    case BI_BAD_TOO_MANY: return "TooMany";
    case BI_BAD_UNALIGNED: return "Unaligned";
    case BI_BAD_OUT_OF_RANGE: return "OutOfRange";
    case BI_BAD_NOT_USER: return "NotUser";
    case BI_BAD_EMPTY: return "Empty";
    case BI_BAD_TOO_LONG: return "TooLong";
    case BI_BAD_FLAGS: return "Flags";
    case BI_BAD_OVERLAP: return "Overlap";
    case BI_BAD_ENTRY: return "Entry";
    case BI_BAD_STACK: return "Stack";
    case BI_BAD_NAME: return "Name";
    case BI_BAD_CHIP: return "Chip";
    case BI_BAD_DIGEST: return "Digest";
    }
    return "Unknown";
}

static bool u16_at(const uint8_t *b, size_t len, size_t at, uint16_t *out) {
    if (at > len || len - at < 2) return false;
    *out = (uint16_t)((uint16_t)b[at] | ((uint16_t)b[at + 1] << 8));
    return true;
}

static bool u32_at(const uint8_t *b, size_t len, size_t at, uint32_t *out) {
    if (at > len || len - at < 4) return false;
    *out = (uint32_t)b[at] | ((uint32_t)b[at + 1] << 8) |
           ((uint32_t)b[at + 2] << 16) | ((uint32_t)b[at + 3] << 24);
    return true;
}

static bool u64_at(const uint8_t *b, size_t len, size_t at, uint64_t *out) {
    uint32_t lo = 0, hi = 0;
    if (!u32_at(b, len, at, &lo) || !u32_at(b, len, at + 4, &hi)) return false;
    *out = (uint64_t)lo | ((uint64_t)hi << 32);
    return true;
}

static uint8_t *read_file_all(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "vimage: %s: %s\n", path, strerror(errno));
        return nullptr;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return nullptr;
    }
    long sz = ftell(f);
    if (sz < 0) {
        fclose(f);
        return nullptr;
    }
    rewind(f);
    uint8_t *buf = malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return nullptr;
    }
    if (sz > 0 && fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        return nullptr;
    }
    fclose(f);
    *out_len = (size_t)sz;
    return buf;
}

typedef struct {
    uint64_t va;
    uint64_t mem_len;
    uint32_t flags;
    uint8_t *data;
    size_t data_len;
} Load;

static int cmp_load(const void *a, const void *b) {
    const Load *la = (const Load *)a;
    const Load *lb = (const Load *)b;
    if (la->va < lb->va) return -1;
    if (la->va > lb->va) return 1;
    return 0;
}

static const char *machine_name(uint16_t m) {
    if (m == CHIP_ELF_AARCH64) return "aarch64";
    if (m == CHIP_ELF_RISCV64) return "riscv64";
    return "unknown";
}

static uint16_t chip_expected_machine(const char *chip) {
    for (size_t i = 0; i < VALANCE_CHIPS_LEN; ++i) {
        if (strcmp(chip, VALANCE_CHIPS[i].name) == 0) return VALANCE_CHIPS[i].elf_machine;
    }
    return 0;
}

static bool pack_elf(const char *path, const char *chip, uint16_t expected_machine, uint64_t stack,
                     uint8_t **out_buf, size_t *out_len) {
    size_t len = 0;
    uint8_t *b = read_file_all(path, &len);
    if (!b) return false;

    if (len < 4 || memcmp(b, "\x7f"
                             "ELF",
                          4) != 0) {
        fprintf(stderr, "vimage: %s: not ELF\n", path);
        free(b);
        return false;
    }
    if (len < 6 || b[4] != 2 || b[5] != 1) {
        fprintf(stderr, "vimage: %s: not 64-bit little-endian\n", path);
        free(b);
        return false;
    }
    uint16_t e_type = 0, e_machine = 0, phentsize = 0, phnum = 0;
    uint64_t entry = 0, phoff = 0;
    if (!u16_at(b, len, 16, &e_type) || !u16_at(b, len, 18, &e_machine) ||
        !u64_at(b, len, 24, &entry) || !u64_at(b, len, 32, &phoff) ||
        !u16_at(b, len, 54, &phentsize) || !u16_at(b, len, 56, &phnum)) {
        fprintf(stderr, "vimage: %s: the file is cut short\n", path);
        free(b);
        return false;
    }
    if (e_type != ET_EXEC) {
        fprintf(stderr, "vimage: %s: not a static executable (ET_EXEC)\n", path);
        free(b);
        return false;
    }
    if (e_machine != CHIP_ELF_AARCH64 && e_machine != CHIP_ELF_RISCV64) {
        fprintf(stderr, "vimage: %s: not aarch64 or riscv64\n", path);
        free(b);
        return false;
    }
    if (e_machine != expected_machine) {
        fprintf(stderr, "vimage: %s: %s ELF does not match chip %s (expected %s)\n",
                path, machine_name(e_machine), chip, machine_name(expected_machine));
        free(b);
        return false;
    }

    Load *loads = nullptr;
    size_t nloads = 0, cloads = 0;
    bool ok = true;

    for (size_t i = 0; i < phnum; ++i) {
        uint64_t at64 = phoff + (uint64_t)i * phentsize;
        if (at64 > len) {
            fprintf(stderr, "vimage: %s: the file is cut short\n", path);
            ok = false;
            break;
        }
        size_t at = (size_t)at64;
        uint32_t kind = 0, pf = 0;
        if (!u32_at(b, len, at, &kind)) {
            fprintf(stderr, "vimage: %s: the file is cut short\n", path);
            ok = false;
            break;
        }
        if (kind == PT_DYNAMIC || kind == PT_INTERP) {
            fprintf(stderr, "vimage: %s: dynamically linked: native programs are static (V-17)\n", path);
            ok = false;
            break;
        }
        if (kind == PT_TLS) {
            fprintf(stderr, "vimage: %s: has thread-local data, which needs Q-18\n", path);
            ok = false;
            break;
        }
        if (kind != PT_LOAD) continue;

        uint64_t off = 0, va = 0, filesz = 0, memsz = 0;
        if (!u32_at(b, len, at + 4, &pf) || !u64_at(b, len, at + 8, &off) ||
            !u64_at(b, len, at + 16, &va) || !u64_at(b, len, at + 32, &filesz) ||
            !u64_at(b, len, at + 40, &memsz)) {
            fprintf(stderr, "vimage: %s: the file is cut short\n", path);
            ok = false;
            break;
        }
        if (memsz == 0) continue;
        if (off > len || filesz > len - off) {
            fprintf(stderr, "vimage: %s: the file is cut short\n", path);
            ok = false;
            break;
        }
        uint64_t lead = va % BI_PAGE;
        size_t dlen = (size_t)(lead + filesz);
        uint8_t *data = calloc(1, dlen ? dlen : 1);
        if (!data) {
            ok = false;
            break;
        }
        if (filesz > 0) memcpy(data + (size_t)lead, b + (size_t)off, (size_t)filesz);
        uint32_t flags = ((pf & 4u) ? BI_READ : 0u) |
                         ((pf & 2u) ? BI_WRITE : 0u) |
                         ((pf & 1u) ? BI_EXEC : 0u);
        if (nloads == cloads) {
            cloads = cloads ? cloads * 2 : 8;
            loads = realloc(loads, cloads * sizeof(*loads));
        }
        loads[nloads++] = (Load){
            .va = va - lead,
            .mem_len = memsz + lead,
            .flags = flags,
            .data = data,
            .data_len = dlen,
        };
    }
    free(b);

    if (ok) {
        if (nloads > 0) qsort(loads, nloads, sizeof(*loads), cmp_load);
        BiPart *parts = calloc(nloads ? nloads : 1, sizeof(*parts));
        for (size_t i = 0; i < nloads; ++i) {
            parts[i] = (BiPart){
                .va = loads[i].va,
                .mem_len = loads[i].mem_len,
                .flags = loads[i].flags,
                .data = loads[i].data,
                .data_len = loads[i].data_len,
            };
        }
        enum BiBad err = bi_write_image(entry, stack, parts, nloads, out_buf, out_len);
        free(parts);
        if (err != BI_OK) {
            fprintf(stderr, "vimage: %s: %s\n", path, bad_name(err));
            ok = false;
        }
    }

    for (size_t i = 0; i < nloads; ++i) free(loads[i].data);
    free(loads);
    return ok;
}

static int list_bundle(const char *path) {
    size_t len = 0;
    uint8_t *b = read_file_all(path, &len);
    if (!b) return 1;
    BiBundle bnd = {};
    enum BiBad err = bi_bundle_parse(b, len, &bnd);
    if (err != BI_OK) {
        fprintf(stderr, "vimage: %s: %s\n", path, bad_name(err));
        free(b);
        return 1;
    }
    BiStr chip = bi_bundle_chip(&bnd);
    printf("chip %.*s, %zu images, %zu bytes\n", (int)chip.len, chip.ptr, bnd.count, len);
    for (size_t i = 0; i < bnd.count; ++i) {
        BiStr n = bi_bundle_name(&bnd, i);
        BiImage img = {};
        if (!bi_bundle_find(&bnd, n.ptr, n.len, &img)) {
            fprintf(stderr, "vimage: an image went missing\n");
            free(b);
            return 1;
        }
        printf("%.*s: entry 0x%llx, stack 0x%llx\n",
               (int)n.len, n.ptr, (unsigned long long)img.entry, (unsigned long long)img.stack);
        for (size_t s = 0; s < img.count; ++s) {
            BiSegment seg = bi_image_segment(&img, s);
            printf("  0x%llx 0x%llx file 0x%llx %c%c%c\n",
                   (unsigned long long)seg.va,
                   (unsigned long long)seg.mem_len,
                   (unsigned long long)seg.file_len,
                   (seg.flags & BI_READ) ? 'r' : '-',
                   (seg.flags & BI_WRITE) ? 'w' : '-',
                   (seg.flags & BI_EXEC) ? 'x' : '-');
        }
    }
    free(b);
    return 0;
}

int main(int argc, char **argv) {
    if (argc >= 2 && strcmp(argv[1], "--list") == 0) {
        if (argc < 3) {
            fprintf(stderr, "vimage: --list <bundle>\n");
            return 1;
        }
        return list_bundle(argv[2]);
    }
    if (argc < 4) {
        fprintf(stderr, "vimage: usage: vimage <known-chip> <out> name=program[:stack-bytes] ... | vimage --list <bundle>\n");
        return 1;
    }
    const char *chip = argv[1];
    const char *out_path = argv[2];
    uint16_t expected_machine = chip_expected_machine(chip);
    if (expected_machine == 0) {
        fprintf(stderr, "vimage: %s: unknown chip\n", chip);
        return 1;
    }
    size_t n = (size_t)(argc - 3);
    BiBundleInput *inputs = calloc(n, sizeof(*inputs));
    char **names = calloc(n, sizeof(*names));
    uint8_t **bufs = calloc(n, sizeof(*bufs));

    bool ok = true;
    for (size_t i = 0; i < n; ++i) {
        const char *arg = argv[3 + i];
        const char *eq = strchr(arg, '=');
        if (!eq) {
            fprintf(stderr, "vimage: %s: want name=program\n", arg);
            ok = false;
            break;
        }
        size_t nlen = (size_t)(eq - arg);
        names[i] = malloc(nlen + 1);
        memcpy(names[i], arg, nlen);
        names[i][nlen] = '\0';

        const char *rest = eq + 1;
        const char *colon = strrchr(rest, ':');
        uint64_t stack = DEFAULT_STACK;
        char *path = nullptr;
        if (colon) {
            char *endp = nullptr;
            errno = 0;
            unsigned long long v = strtoull(colon + 1, &endp, 10);
            // strtoull would take a space or a sign first: a stack is digits only.
            if (colon[1] < '0' || colon[1] > '9' || errno != 0 || *endp != '\0') {
                fprintf(stderr, "vimage: %s: a stack is a number of bytes\n", arg);
                ok = false;
                break;
            }
            stack = (uint64_t)v;
            size_t plen = (size_t)(colon - rest);
            path = malloc(plen + 1);
            memcpy(path, rest, plen);
            path[plen] = '\0';
        } else {
            path = strdup(rest);
        }

        size_t ilen = 0;
        if (!pack_elf(path, chip, expected_machine, stack, &bufs[i], &ilen)) {
            free(path);
            ok = false;
            break;
        }
        free(path);
        inputs[i] = (BiBundleInput){ .name = names[i], .data = bufs[i], .data_len = ilen };
    }

    int rc = 1;
    if (ok) {
        uint8_t *out_buf = nullptr;
        size_t out_len = 0;
        enum BiBad err = bi_write_bundle(chip, inputs, n, &out_buf, &out_len);
        if (err != BI_OK) {
            fprintf(stderr, "vimage: %s\n", bad_name(err));
        } else {
            FILE *f = fopen(out_path, "wb");
            if (!f || (out_len > 0 && fwrite(out_buf, 1, out_len, f) != out_len)) {
                fprintf(stderr, "vimage: %s: %s\n", out_path, strerror(errno));
                if (f) fclose(f);
            } else {
                fclose(f);
                rc = 0;
            }
            free(out_buf);
        }
    }

    for (size_t i = 0; i < n; ++i) {
        free(names[i]);
        free(bufs[i]);
    }
    free(names);
    free(bufs);
    free(inputs);
    return rc;
}
