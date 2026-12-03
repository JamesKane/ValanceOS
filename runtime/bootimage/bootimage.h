// SPDX-License-Identifier: BSD-2-Clause
// The boot image: what the kernel starts domains from, with no ELF parser in it.
// Freestanding C23: depends only on <stddef.h> and <stdint.h>.
#pragma once

#include <stddef.h>
#include <stdint.h>

static constexpr uint64_t BI_PAGE = 4096;
static constexpr uint32_t BI_VERSION = 1;
static constexpr size_t BI_IMAGE_HEADER = 64;
static constexpr size_t BI_SEGMENT_BYTES = 40;
static constexpr size_t BI_BUNDLE_HEADER = 80;
static constexpr size_t BI_ENTRY_BYTES = 48;
static constexpr size_t BI_NAME_BYTES = 32;
static constexpr size_t BI_CHIP_BYTES = 16;
static constexpr size_t BI_MAX_SEGMENTS = 16;
static constexpr size_t BI_MAX_IMAGES = 64;
static constexpr uint64_t BI_MAX_STACK = 1ULL << 30;
static constexpr uint64_t BI_USER_TOP = 0x4'0000'0000ULL;

static constexpr uint32_t BI_READ = 1;
static constexpr uint32_t BI_WRITE = 2;
static constexpr uint32_t BI_EXEC = 4;

enum BiBad : uint32_t {
    BI_OK = 0,
    BI_BAD_SHORT,
    BI_BAD_MAGIC,
    BI_BAD_VERSION,
    BI_BAD_LENGTH,
    BI_BAD_RESERVED,
    BI_BAD_TOO_MANY,
    BI_BAD_UNALIGNED,
    BI_BAD_OUT_OF_RANGE,
    BI_BAD_NOT_USER,
    BI_BAD_EMPTY,
    BI_BAD_TOO_LONG,
    BI_BAD_FLAGS,
    BI_BAD_OVERLAP,
    BI_BAD_ENTRY,
    BI_BAD_STACK,
    BI_BAD_NAME,
    BI_BAD_CHIP,
    BI_BAD_DIGEST,
};

typedef struct {
    uint64_t va;
    uint64_t mem_len;
    uint64_t file_off;
    uint64_t file_len;
    uint32_t flags;
} BiSegment;

typedef struct {
    const uint8_t *bytes;
    size_t len;
    size_t count;
    uint64_t entry;
    uint64_t stack;
} BiImage;

typedef struct {
    const uint8_t *bytes;
    size_t len;
    size_t count;
} BiBundle;

typedef struct {
    const char *ptr;
    size_t len;
} BiStr;

void bi_sha256(const uint8_t *data, size_t len, uint8_t out[32]);

enum BiBad bi_image_parse(const uint8_t *bytes, size_t len, BiImage *out);
BiSegment bi_image_segment(const BiImage *img, size_t idx);
const uint8_t *bi_image_payload(const BiImage *img, const BiSegment *seg, size_t *out_len);

enum BiBad bi_bundle_parse(const uint8_t *bytes, size_t len, BiBundle *out);
BiStr bi_bundle_chip(const BiBundle *bundle);
BiStr bi_bundle_name(const BiBundle *bundle, size_t idx);
bool bi_bundle_find(const BiBundle *bundle, const char *name, size_t name_len, BiImage *out);
bool bi_bundle_find_cstr(const BiBundle *bundle, const char *name, BiImage *out);
enum BiBad bi_bundle_for_chip(const BiBundle *bundle, const char *chip, size_t chip_len);
enum BiBad bi_bundle_for_chip_cstr(const BiBundle *bundle, const char *chip);
