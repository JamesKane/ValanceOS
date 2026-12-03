// SPDX-License-Identifier: BSD-2-Clause
// Syscall, trap, and interrupt decoding.
#include "qk_core.h"

QkCall qk_sys_decode(uint64_t number, uint64_t a, uint64_t b) {
    switch (number) {
    case QK_SYS_DEBUG: return (QkCall){ .kind = QK_CALL_DEBUG, .a = a, .b = b };
    case QK_SYS_EXIT:  return (QkCall){ .kind = QK_CALL_EXIT, .a = a };
    case QK_SYS_STOP:  return (QkCall){ .kind = QK_CALL_STOP, .a = a };
    default:           return (QkCall){ .kind = QK_CALL_UNKNOWN };
    }
}

QkTrap qk_sys_classify(uint64_t esr) {
    uint8_t ec = (uint8_t)((esr >> 26) & 0x3fu);
    switch (ec) {
    case 0x15: return (QkTrap){ .kind = QK_TRAP_CALL, .ec = ec };
    case 0x20: return (QkTrap){ .kind = QK_TRAP_INSTRUCTION, .ec = ec };
    case 0x24: return (QkTrap){ .kind = QK_TRAP_DATA, .ec = ec };
    case 0x22: return (QkTrap){ .kind = QK_TRAP_PC, .ec = ec };
    case 0x26: return (QkTrap){ .kind = QK_TRAP_SP, .ec = ec };
    case 0x00:
    case 0x0e:
    case 0x18: return (QkTrap){ .kind = QK_TRAP_ILLEGAL, .ec = ec };
    default:   return (QkTrap){ .kind = QK_TRAP_OTHER, .ec = ec };
    }
}

QkIrq qk_sys_interrupt(uint32_t id) {
    if (id == QK_TIMER_LINE) return (QkIrq){ .kind = QK_IRQ_TIMER, .id = id };
    if (id >= 1020 && id <= 1023) return (QkIrq){ .kind = QK_IRQ_SPURIOUS, .id = id };
    return (QkIrq){ .kind = QK_IRQ_OTHER, .id = id };
}
