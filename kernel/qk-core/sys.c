// SPDX-License-Identifier: BSD-2-Clause
// Compact syscall (0..N), trap, and interrupt decoding.
#include "qk_core.h"

// A slot argument is 32 bits. One with more is no slot, and is not cut down into one.
static bool fits_slots(uint64_t number, uint64_t a, uint64_t b, uint64_t c) {
    bool first = false, second = false, third = false;
    switch (number) {
    case QK_SYS_CALL:
    case QK_SYS_REPLY: first = third = true; break; // the endpoint, and the gift
    case QK_SYS_WS_WATCH: first = second = true; break;
    case QK_SYS_TRY_RECV:
    case QK_SYS_SIGNAL_RAISE:
    case QK_SYS_WS_UNWATCH:
    case QK_SYS_WS_WAIT: first = true; break;
    default: break;
    }
    return (!first || a <= UINT32_MAX) && (!second || b <= UINT32_MAX) && (!third || c <= UINT32_MAX);
}

QkCall qk_sys_decode(uint64_t number, uint64_t a, uint64_t b, uint64_t c) {
    if (!fits_slots(number, a, b, c)) return (QkCall){ .kind = QK_CALL_UNKNOWN };
    switch (number) {
    case QK_SYS_EXIT: return (QkCall){ .kind = QK_CALL_EXIT, .a = a };
    case QK_SYS_DEBUG: return (QkCall){ .kind = QK_CALL_DEBUG, .a = a, .b = b };
    case QK_SYS_KILL: return (QkCall){ .kind = QK_CALL_KILL, .a = a };
    case QK_SYS_CLOSE: return (QkCall){ .kind = QK_CALL_CLOSE, .a = a };
    case QK_SYS_CALL: return (QkCall){ .kind = QK_CALL_CALL, .a = a, .b = b, .c = c };
    case QK_SYS_TRY_RECV: return (QkCall){ .kind = QK_CALL_TRY_RECV, .a = a, .b = b };
    case QK_SYS_REPLY: return (QkCall){ .kind = QK_CALL_REPLY, .a = a, .b = b, .c = c };
    case QK_SYS_SIGNAL_RAISE: return (QkCall){ .kind = QK_CALL_SIGNAL_RAISE, .a = a };
    case QK_SYS_WS_WATCH: return (QkCall){ .kind = QK_CALL_WS_WATCH, .a = a, .b = b, .c = c };
    case QK_SYS_WS_UNWATCH: return (QkCall){ .kind = QK_CALL_WS_UNWATCH, .a = a, .b = b };
    case QK_SYS_WS_WAIT: return (QkCall){ .kind = QK_CALL_WS_WAIT, .a = a, .b = b };
    case QK_SYS_LEASE_END: return (QkCall){ .kind = QK_CALL_LEASE_END, .a = a };
    case QK_SYS_LEASE_RELEASE: return (QkCall){ .kind = QK_CALL_LEASE_RELEASE, .a = a };
    case QK_SYS_LEASE_DONE: return (QkCall){ .kind = QK_CALL_LEASE_DONE, .a = a, .b = b };
    default: return (QkCall){ .kind = QK_CALL_UNKNOWN };
    }
}
