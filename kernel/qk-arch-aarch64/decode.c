// SPDX-License-Identifier: BSD-2-Clause
// Pure AArch64 ESR_EL1 and GICv3 INTID classification (host-testable, no asm).
#include "../qk-core/qk_core.h"

static constexpr uint32_t AARCH64_TIMER_LINE = 27;

enum QkTrapKind qk_arch_classify_trap(uint64_t esr) {
    uint8_t ec = (uint8_t)((esr >> 26) & 0x3fu);
    switch (ec) {
    case 0x15: return QK_TRAP_CALL;
    case 0x20: return QK_TRAP_INSTRUCTION;
    case 0x24: return QK_TRAP_DATA;
    case 0x22: return QK_TRAP_PC;
    case 0x26: return QK_TRAP_SP;
    case 0x00:
    case 0x0e:
    case 0x18: return QK_TRAP_ILLEGAL;
    default: return QK_TRAP_OTHER;
    }
}

enum QkIrqKind qk_arch_classify_irq(uint64_t iar) {
    uint32_t id = (uint32_t)iar;
    if (id == AARCH64_TIMER_LINE) return QK_IRQ_TIMER;
    if (id >= 1020 && id <= 1023) return QK_IRQ_SPURIOUS;
    return QK_IRQ_OTHER;
}
