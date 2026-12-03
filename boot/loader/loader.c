// SPDX-License-Identifier: BSD-2-Clause
// The UEFI loader: reads the boot image, checks it while the firmware can still
// say so, loads the kernel out of it, gathers entropy, and hands over.
// Freestanding C23 for AArch64 UEFI PE/COFF.
#include "../../runtime/bootimage/bootimage.h"
#include "../../runtime/handoff/handoff.h"

typedef size_t EfiStatus;
typedef void *EfiHandle;

static constexpr EfiStatus EFI_OK = 0;
static constexpr size_t PAGE_BYTES = 4096;

typedef struct {
    uint32_t d1;
    uint16_t d2;
    uint16_t d3;
    uint8_t d4[8];
} EfiGuid;

static constexpr EfiGuid GUID_LOADED_IMAGE = { 0x5b1b31a1u, 0x9562u, 0x11d2u, { 0x8e, 0x3f, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b } };
static constexpr EfiGuid GUID_SIMPLE_FS = { 0x964e5b22u, 0x6459u, 0x11d2u, { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b } };
static constexpr EfiGuid GUID_RNG = { 0x3152bca5u, 0xeadeu, 0x433du, { 0x86, 0x2e, 0xc0, 0x1c, 0xdc, 0x29, 0x1f, 0x44 } };
static constexpr EfiGuid GUID_ACPI20 = { 0x8868e871u, 0xe4f1u, 0x11d3u, { 0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81 } };
static constexpr EfiGuid GUID_DTB = { 0xb1b621d5u, 0xf19cu, 0x41a5u, { 0x83, 0x0b, 0xd9, 0x15, 0x2c, 0x69, 0xaa, 0xe0 } };

static bool guid_eq(const EfiGuid *a, const EfiGuid *b) {
    if (a->d1 != b->d1 || a->d2 != b->d2 || a->d3 != b->d3) return false;
    for (size_t i = 0; i < 8; ++i) {
        if (a->d4[i] != b->d4[i]) return false;
    }
    return true;
}

typedef struct {
    uint64_t signature;
    uint32_t revision;
    uint32_t size;
    uint32_t crc;
    uint32_t reserved;
} EfiTableHeader;

typedef struct EfiTextOut EfiTextOut;
struct EfiTextOut {
    uintptr_t reset;
    EfiStatus (*output)(EfiTextOut *, const uint16_t *);
};

typedef struct {
    EfiGuid guid;
    const void *table;
} EfiConfigEntry;

typedef struct EfiBootServices EfiBootServices;
typedef struct {
    EfiTableHeader header;
    const uint16_t *vendor;
    uint32_t revision;
    EfiHandle in_handle;
    void *con_in;
    EfiHandle out_handle;
    EfiTextOut *con_out;
    EfiHandle err_handle;
    void *err;
    void *runtime;
    const EfiBootServices *boot;
    size_t entries;
    const EfiConfigEntry *config;
} EfiSystemTable;

struct EfiBootServices {
    EfiTableHeader header;
    uintptr_t raise_tpl, restore_tpl;
    EfiStatus (*allocate_pages)(uint32_t, uint32_t, size_t, uint64_t *);
    uintptr_t free_pages;
    EfiStatus (*get_memory_map)(size_t *, uint8_t *, size_t *, size_t *, uint32_t *);
    uintptr_t allocate_pool, free_pool;
    uintptr_t create_event, set_timer, wait_for_event, signal_event, close_event, check_event;
    uintptr_t install_protocol, reinstall_protocol, uninstall_protocol;
    EfiStatus (*handle_protocol)(EfiHandle, const EfiGuid *, void **);
    uintptr_t reserved, register_notify, locate_handle, locate_device_path, install_config;
    uintptr_t load_image, start_image, exit_fn, unload_image;
    EfiStatus (*exit_boot_services)(EfiHandle, size_t);
    uintptr_t next_count, stall, set_watchdog;
    uintptr_t connect, disconnect, open_protocol, close_protocol, open_info;
    uintptr_t protocols_per_handle, locate_handle_buffer;
    EfiStatus (*locate_protocol)(const EfiGuid *, void *, void **);
};

typedef struct {
    uint32_t revision;
    EfiHandle parent;
    EfiSystemTable *system;
    EfiHandle device;
} EfiLoadedImage;

typedef struct EfiFile EfiFile;
typedef struct EfiSimpleFs EfiSimpleFs;
struct EfiSimpleFs {
    uint64_t revision;
    EfiStatus (*open_volume)(EfiSimpleFs *, EfiFile **);
};

struct EfiFile {
    uint64_t revision;
    EfiStatus (*open)(EfiFile *, EfiFile **, const uint16_t *, uint64_t, uint64_t);
    uintptr_t close, delete_fn;
    EfiStatus (*read)(EfiFile *, size_t *, uint8_t *);
    uintptr_t write;
    EfiStatus (*get_position)(EfiFile *, uint64_t *);
    EfiStatus (*set_position)(EfiFile *, uint64_t);
};

typedef struct EfiRng EfiRng;
struct EfiRng {
    uintptr_t get_info;
    EfiStatus (*get_rng)(EfiRng *, const EfiGuid *, size_t, uint8_t *);
};

typedef struct {
    uint32_t kind;
    uint32_t pad;
    uint64_t base;
    uint64_t virt;
    uint64_t pages;
    uint64_t attribute;
} EfiDescriptor;

static constexpr uint32_t ALLOCATE_ANY = 0;
static constexpr uint32_t ALLOCATE_ADDRESS = 2;
static constexpr uint32_t LOADER_CODE = 1;
static constexpr uint32_t LOADER_DATA = 2;

// Compiler-generated freestanding helpers.
// The compiler emits calls to these, and nothing else declares them.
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

typedef struct {
    EfiTextOut *con;
    const EfiBootServices *boot;
} Efi;

static void efi_say(const Efi *efi, const char *s) {
    uint16_t buf[128];
    while (*s) {
        size_t n = 0;
        while (*s && n < 126) buf[n++] = (uint16_t)(uint8_t)(*s++);
        buf[n] = 0;
        efi->con->output(efi->con, buf);
    }
}

static const char *efi_pages(const Efi *efi, uint32_t how, uint32_t kind, uint64_t at, size_t bytes, uint64_t *out) {
    uint64_t a = at;
    size_t pages = (bytes + PAGE_BYTES - 1) / PAGE_BYTES;
    if (efi->boot->allocate_pages(how, kind, pages, &a) != EFI_OK) return "no memory there";
    *out = a;
    return nullptr;
}

static const char *efi_read_file(const Efi *efi, EfiHandle image, const uint16_t *name, uint64_t *out_at, size_t *out_len) {
    void *p = nullptr;
    if (efi->boot->handle_protocol(image, &GUID_LOADED_IMAGE, &p) != EFI_OK) return "no loaded image protocol";
    EfiHandle device = ((EfiLoadedImage *)p)->device;
    if (efi->boot->handle_protocol(device, &GUID_SIMPLE_FS, &p) != EFI_OK) return "not loaded from a file system";
    EfiSimpleFs *fs = (EfiSimpleFs *)p;
    EfiFile *root = nullptr;
    if (fs->open_volume(fs, &root) != EFI_OK) return "can't open the volume";
    EfiFile *f = nullptr;
    if (root->open(root, &f, name, 1, 0) != EFI_OK) return "no boot image at \\valance\\boot.img";
    uint64_t len = 0;
    if (f->set_position(f, UINT64_MAX) != EFI_OK ||
        f->get_position(f, &len) != EFI_OK ||
        f->set_position(f, 0) != EFI_OK) {
        return "can't size the boot image";
    }
    uint64_t at = 0;
    const char *err = efi_pages(efi, ALLOCATE_ANY, LOADER_DATA, 0, (size_t)len, &at);
    if (err) return err;
    size_t n = (size_t)len;
    if (f->read(f, &n, (uint8_t *)(uintptr_t)at) != EFI_OK || n != (size_t)len) {
        return "can't read the boot image";
    }
    *out_at = at;
    *out_len = n;
    return nullptr;
}

#if defined(__aarch64__)
static bool cpu_random(uint8_t out[32]) {
    uint64_t id = 0;
    __asm__ volatile("mrs %0, ID_AA64ISAR0_EL1" : "=r"(id));
    if (((id >> 60) & 0xfu) == 0) return false;
    for (size_t i = 0; i < 4; ++i) {
        uint64_t v = 0, failed = 0;
        __asm__ volatile(
            "mrs %0, S3_3_C2_C4_0\n"
            "cset %1, eq"
            : "=r"(v), "=r"(failed));
        if (failed != 0) return false;
        for (size_t j = 0; j < 8; ++j) out[i * 8 + j] = (uint8_t)(v >> (j * 8));
    }
    return true;
}

static uint64_t counter_now(void) {
    uint64_t t = 0;
    __asm__ volatile("mrs %0, CNTPCT_EL0" : "=r"(t));
    return t;
}

static uint32_t current_el(void) {
    uint64_t v = 0;
    __asm__ volatile("mrs %0, CurrentEL" : "=r"(v));
    return (uint32_t)((v >> 2) & 3u);
}

static void clean_range(uint64_t a, uint64_t n) {
    for (uint64_t p = a & ~63ULL; p < a + n; p += 64) {
        __asm__ volatile("dc cvac, %0" ::"r"(p) : "memory");
    }
}

static void mem_barrier(void) {
    __asm__ volatile("dsb sy" ::: "memory");
}

[[noreturn]] static void enter_kernel(uint64_t entry, uint64_t handoff) {
    register uint64_t x1 __asm__("x1") = handoff;
    register uint64_t x2 __asm__("x2") = entry;
    __asm__ volatile(
        "msr daifset, #0xf\n"
        "mrs x9, CurrentEL\n"
        "cmp x9, #8\n"
        "b.eq 2f\n"
        "mrs x9, sctlr_el1\n"
        "bic x9, x9, #1\n"
        "bic x9, x9, #4\n"
        "bic x9, x9, #0x1000\n"
        "msr sctlr_el1, x9\n"
        "b 3f\n"
        "2:\n"
        "mrs x9, sctlr_el2\n"
        "bic x9, x9, #1\n"
        "bic x9, x9, #4\n"
        "bic x9, x9, #0x1000\n"
        "msr sctlr_el2, x9\n"
        "3:\n"
        "isb\n"
        "ic iallu\n"
        "dsb sy\n"
        "isb\n"
        "mov x0, x1\n"
        "br x2\n" ::"r"(x1),
        "r"(x2) : "x0", "x9", "memory");
    __builtin_unreachable();
}
#elif defined(__riscv)
static bool cpu_random(uint8_t out[32]) {
    (void)out;
    return false;
}

static uint64_t counter_now(void) {
    uint64_t t = 0;
    __asm__ volatile("rdtime %0" : "=r"(t));
    return t;
}

static uint32_t current_el(void) {
    return 1; // S-mode
}

static void clean_range(uint64_t a, uint64_t n) {
    (void)a;
    (void)n;
}

static void mem_barrier(void) {
    __asm__ volatile("fence rw, rw\nfence.i" ::: "memory");
}

[[noreturn]] static void enter_kernel(uint64_t entry, uint64_t handoff) {
    register uint64_t a0 __asm__("a0") = handoff;
    register uint64_t t0 __asm__("t0") = entry;
    __asm__ volatile(
        "csrci sstatus, 2\n"
        "csrw sie, zero\n"
        "csrw satp, zero\n"
        "sfence.vma\n"
        "fence.i\n"
        "jr %1\n" ::"r"(a0),
        "r"(t0) : "memory");
    __builtin_unreachable();
}
#else
#error "unsupported architecture"
#endif

static uint32_t gather_seed(const Efi *efi, uint8_t seed_out[32]) {
    uint8_t pool[72] = {};
    uint32_t from = 0;
    void *p = nullptr;
    if (efi->boot->locate_protocol(&GUID_RNG, nullptr, &p) == EFI_OK) {
        EfiRng *r = (EfiRng *)p;
        if (r->get_rng(r, nullptr, 32, pool) == EFI_OK) from |= HO_FROM_FIRMWARE;
    }
    uint8_t cpu[32] = {};
    if (cpu_random(cpu)) {
        memcpy(pool + 32, cpu, 32);
        from |= HO_FROM_CPU;
    }
    uint64_t t = counter_now();
    for (size_t i = 0; i < 8; ++i) pool[64 + i] = (uint8_t)(t >> (i * 8));
    bi_sha256(pool, sizeof(pool), seed_out);
    return from == 0 ? HO_FROM_COUNTER : from;
}

static enum HoBad add_map(HoRegions *m, const uint8_t *buf, size_t size, size_t stride) {
    for (size_t off = 0; off + stride <= size; off += stride) {
        EfiDescriptor d = {};
        memcpy(&d, buf + off, sizeof(d));
        enum HoKind kind = HO_KIND_RESERVED;
        switch (d.kind) {
        case 1:
        case 2:
        case 3:
        case 4:
        case 7: kind = HO_KIND_FREE; break;
        case 5:
        case 6: kind = HO_KIND_RUNTIME; break;
        case 8: kind = HO_KIND_UNUSABLE; break;
        case 9: kind = HO_KIND_TABLES; break;
        case 11:
        case 12: continue;
        default: kind = HO_KIND_RESERVED; break;
        }
        enum HoBad err = ho_regions_claim(m, d.base, d.pages * HO_PAGE, kind);
        if (err != HO_OK) return err;
    }
    return HO_OK;
}

static enum HoBad keep_table(HoRegions *m, uint64_t at, uint64_t bytes) {
    uint64_t a = at & ~(HO_PAGE - 1);
    uint64_t e = (at + bytes + HO_PAGE - 1) & ~(HO_PAGE - 1);
    bool is_free = false;
    for (size_t i = 0; i < m->n; ++i) {
        if (m->list[i].kind == HO_KIND_FREE && m->list[i].base < e && a < ho_region_end(m->list[i])) {
            is_free = true;
            break;
        }
    }
    if (is_free) return ho_regions_claim(m, a, e - a, HO_KIND_TABLES);
    return HO_OK;
}

static HoRegions g_map;

static const char *load_and_boot(EfiHandle image, const EfiSystemTable *st, const Efi *efi) {
    static constexpr uint16_t NAME[] = u"\\valance\\boot.img";
    uint64_t bundle_at = 0;
    size_t bundle_len = 0;
    const char *err = efi_read_file(efi, image, NAME, &bundle_at, &bundle_len);
    if (err) return err;

    BiBundle bundle = {};
    if (bi_bundle_parse((const uint8_t *)(uintptr_t)bundle_at, bundle_len, &bundle) != BI_OK) {
        return "the boot image is damaged";
    }
    BiImage kernel = {};
    if (!bi_bundle_find_cstr(&bundle, "kernel", &kernel)) {
        return "the boot image has no kernel";
    }

    uint64_t span_base[BI_MAX_SEGMENTS] = {};
    uint64_t span_len[BI_MAX_SEGMENTS] = {};
    size_t nspans = kernel.count;
    for (size_t i = 0; i < nspans; ++i) {
        BiSegment s = bi_image_segment(&kernel, i);
        uint64_t len = (s.mem_len + HO_PAGE - 1) & ~(HO_PAGE - 1);
        uint64_t got = 0;
        if (efi_pages(efi, ALLOCATE_ADDRESS, LOADER_CODE, s.va, (size_t)len, &got) != nullptr) {
            return "the kernel's address is taken";
        }
        memset((void *)(uintptr_t)s.va, 0, (size_t)len);
        size_t plen = 0;
        const uint8_t *p = bi_image_payload(&kernel, &s, &plen);
        if (plen > 0) memcpy((void *)(uintptr_t)s.va, p, plen);
        span_base[i] = s.va;
        span_len[i] = len;
    }

    uint64_t stack = 0, block = 0, map_at = 0;
    size_t block_bytes = HO_HEADER + HO_MAX_REGIONS * HO_REGION_BYTES;
    size_t map_bytes = 256 * 1024;
    if ((err = efi_pages(efi, ALLOCATE_ANY, LOADER_DATA, 0, (size_t)kernel.stack, &stack)) != nullptr) return err;
    if ((err = efi_pages(efi, ALLOCATE_ANY, LOADER_DATA, 0, block_bytes, &block)) != nullptr) return err;
    if ((err = efi_pages(efi, ALLOCATE_ANY, LOADER_DATA, 0, map_bytes, &map_at)) != nullptr) return err;

    uint8_t seed[32] = {};
    uint32_t entropy = gather_seed(efi, seed);
    uint64_t rsdp = 0, dtb = 0;
    for (size_t i = 0; i < st->entries; ++i) {
        if (guid_eq(&st->config[i].guid, &GUID_ACPI20)) rsdp = (uint64_t)(uintptr_t)st->config[i].table;
        if (guid_eq(&st->config[i].guid, &GUID_DTB)) dtb = (uint64_t)(uintptr_t)st->config[i].table;
    }
    uint64_t dtb_len = 0;
    if (dtb != 0) {
        const uint8_t *dp = (const uint8_t *)(uintptr_t)(dtb + 4);
        dtb_len = ((uint64_t)dp[0] << 24) | ((uint64_t)dp[1] << 16) | ((uint64_t)dp[2] << 8) | dp[3];
    }

    for (int attempt = 0; attempt < 3; ++attempt) {
        size_t size = map_bytes, key = 0, stride = 0;
        uint32_t version = 0;
        if (efi->boot->get_memory_map(&size, (uint8_t *)(uintptr_t)map_at, &key, &stride, &version) != EFI_OK) {
            return "can't read the memory map";
        }
        if (stride < sizeof(EfiDescriptor)) return "a memory map entry is too short";
        ho_regions_init(&g_map);
        if (add_map(&g_map, (const uint8_t *)(uintptr_t)map_at, size, stride) != HO_OK) {
            return "the handoff doesn't check out";
        }
        for (size_t i = 0; i < nspans; ++i) {
            if (ho_regions_claim(&g_map, span_base[i], span_len[i], HO_KIND_KERNEL) != HO_OK) {
                return "the handoff doesn't check out";
            }
        }
        uint64_t blen_aligned = ((uint64_t)bundle_len + HO_PAGE - 1) & ~(HO_PAGE - 1);
        uint64_t hlen_aligned = ((uint64_t)block_bytes + HO_PAGE - 1) & ~(HO_PAGE - 1);
        if (ho_regions_claim(&g_map, bundle_at, blen_aligned, HO_KIND_BUNDLE) != HO_OK ||
            ho_regions_claim(&g_map, stack, kernel.stack, HO_KIND_STACK) != HO_OK ||
            ho_regions_claim(&g_map, block, hlen_aligned, HO_KIND_HANDOFF) != HO_OK) {
            return "the handoff doesn't check out";
        }
        if (rsdp != 0 && keep_table(&g_map, rsdp, 36) != HO_OK) return "the handoff doesn't check out";
        if (dtb != 0 && keep_table(&g_map, dtb, dtb_len) != HO_OK) return "the handoff doesn't check out";

        HoFacts facts = {
            .entropy = entropy,
            .level = current_el(),
            .at = block,
            .rsdp = rsdp,
            .dtb = dtb,
            .bundle = bundle_at,
            .bundle_len = (uint64_t)bundle_len,
            .stack_top = stack + kernel.stack,
        };
        memcpy(facts.seed, seed, 32);
        size_t written = 0;
        if (ho_write((uint8_t *)(uintptr_t)block, block_bytes, &facts, &g_map, &written) != HO_OK) {
            return "the handoff doesn't check out";
        }
        if (efi->boot->exit_boot_services(image, key) == EFI_OK) {
            for (size_t i = 0; i < nspans; ++i) clean_range(span_base[i], span_len[i]);
            clean_range(bundle_at, (uint64_t)bundle_len);
            clean_range(block, (uint64_t)block_bytes);
            mem_barrier();
            enter_kernel(kernel.entry, block);
        }
    }
    return "the firmware wouldn't let go";
}

EfiStatus efi_main(EfiHandle image, const EfiSystemTable *st) {
    Efi efi = { .con = st->con_out, .boot = st->boot };
    efi_say(&efi, "valance: loading\r\n");
    const char *err = load_and_boot(image, st, &efi);
    if (!err) return EFI_OK;
    efi_say(&efi, "valance: ");
    efi_say(&efi, err);
    efi_say(&efi, "\r\n");
    return 1;
}
