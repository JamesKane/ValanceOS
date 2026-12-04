// SPDX-License-Identifier: BSD-2-Clause
// Development-only kernel runtime hooks (linked only into qk-debug / qk-rv64-debug).
// Freestanding C23.
#include "../../runtime/bootimage/bootimage.h"
#include "qk_arch.h"
#include "qk_debug.h"

uint64_t qk_debug_sys_write(uint64_t root, const char *dom_name, uint64_t slices, uint64_t ptr, uint64_t len,
                            const QkPhys *phys) {
    if (ptr == 0 && len == QK_DEBUG_SLICES) return slices;
    if (len > QK_DEBUG_MAX) return QK_REFUSED;
    uint8_t buf[QK_DEBUG_MAX];
    size_t n = (size_t)len;
    if (!qk_mmu_copy_from_user(root, ptr, buf, n, phys)) return QK_REFUSED;
    qk_rt_put("[");
    qk_rt_put(dom_name);
    qk_rt_put("] ");
    for (size_t i = 0; i < n; ++i) {
        uint8_t ch = (buf[i] >= 0x20u && buf[i] <= 0x7eu) ? buf[i] : (uint8_t)'?';
        qk_arch_putc(ch);
    }
    qk_rt_put("\r\n");
    return 0;
}

void qk_debug_check_bundle_intact(const uint8_t *image, size_t len) {
    qk_rt_field("intact", bi_bundle_parse(image, len, nullptr) == BI_OK ? 1u : 0u);
}
