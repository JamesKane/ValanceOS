// SPDX-License-Identifier: BSD-2-Clause
// Shared chip-to-ISA table for tools/machc and tools/vimage so both agree on
// which chips exist and which ELF e_machine each chip accepts.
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
