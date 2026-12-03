// SPDX-License-Identifier: BSD-2-Clause
// Canonical table of supported machine chips and their ELF e_machine values.
// Shared by tools/machc and tools/vimage so neither can drift from the other.
#pragma once

#include <stddef.h>
#include <stdint.h>

static constexpr uint16_t CHIP_ELF_AARCH64 = 183;
static constexpr uint16_t CHIP_ELF_RISCV64 = 243;

typedef struct {
    const char *name;
    uint16_t elf_machine;
} ChipSpec;

static const ChipSpec VALANCE_CHIPS[] = {
    { "sky1", CHIP_ELF_AARCH64 },
    { "q8b", CHIP_ELF_AARCH64 },
    { "k3", CHIP_ELF_RISCV64 },
    { "virt", CHIP_ELF_AARCH64 },
    { "virt_rv64", CHIP_ELF_RISCV64 },
};

static constexpr size_t VALANCE_CHIPS_LEN = sizeof(VALANCE_CHIPS) / sizeof(VALANCE_CHIPS[0]);
