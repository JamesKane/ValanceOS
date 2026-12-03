// SPDX-License-Identifier: BSD-2-Clause
// Pure RISC-V 64 scause classification (host-testable, no asm).
#include "../qk-core/qk_core.h"

enum QkTrapKind qk_arch_classify_trap(uint64_t scause) {
    if ((scause >> 63) != 0) return QK_TRAP_OTHER;
    switch (scause) {
    case 8: return QK_TRAP_CALL;
    case 1:
    case 12: return QK_TRAP_INSTRUCTION;
    case 5:
    case 7:
    case 13:
    case 15: return QK_TRAP_DATA;
    case 2: return QK_TRAP_ILLEGAL;
    case 0: return QK_TRAP_PC;
    default: return QK_TRAP_OTHER;
    }
}

enum QkIrqKind qk_arch_classify_irq(uint64_t scause) {
    if ((scause >> 63) == 0) return QK_IRQ_OTHER;
    uint64_t code = scause & ~(1ULL << 63);
    if (code == 5) return QK_IRQ_TIMER;
    return QK_IRQ_OTHER;
}
