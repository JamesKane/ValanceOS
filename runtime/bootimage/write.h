// SPDX-License-Identifier: BSD-2-Clause
// Writing boot images and bundles, for host tools.
#pragma once

#include "bootimage.h"

typedef struct {
    uint64_t va;
    uint64_t mem_len;
    uint32_t flags;
    const uint8_t *data;
    size_t data_len;
} BiPart;

typedef struct {
    const char *name;
    const uint8_t *data;
    size_t data_len;
} BiBundleInput;

// Caller frees *out_buf with free().
enum BiBad bi_write_image(uint64_t entry, uint64_t stack,
                          const BiPart *parts, size_t count,
                          uint8_t **out_buf, size_t *out_len);

enum BiBad bi_write_bundle(const char *chip,
                           const BiBundleInput *images, size_t count,
                           uint8_t **out_buf, size_t *out_len);
