// SPDX-License-Identifier: BSD-2-Clause
// AArch64 boot entry, EL2->EL1 drop, exception vectors, and user context switch.

    .section .text.boot, "ax"
    .global _start
_start:
    msr daifset, #0xf
    ldr x1, [x0, #96]
    mov sp, x1
    mrs x9, CurrentEL
    cmp x9, #8
    b.ne 1f
    // EL2: this kernel is an EL1 kernel. E2H goes, if the firmware set it.
    mov x9, #(1 << 31)
    msr hcr_el2, x9
    isb
    mov x9, #3
    msr cnthctl_el2, x9
    msr cntvoff_el2, xzr
    mov x9, #0x33ff
    msr cptr_el2, x9
    msr vttbr_el2, xzr
    msr hstr_el2, xzr
    // What EL1 reads as MIDR and MPIDR comes from these, and reset leaves them unknown.
    // The kernel finds its redistributor by MPIDR.
    mrs x9, midr_el1
    msr vpidr_el2, x9
    mrs x9, mpidr_el1
    msr vmpidr_el2, x9
    // EL1 can't reach the GIC's registers unless this says so.
    mrs x9, id_aa64pfr0_el1
    ubfx x9, x9, #24, #4
    cbz x9, 3f
    mov x9, #0xf
    msr icc_sre_el2, x9
3:
    movz x9, #0x0800
    movk x9, #0x30d0, lsl #16
    msr sctlr_el1, x9
    msr sp_el1, x1
    mov x9, #0x3c5
    msr spsr_el2, x9
    adr x9, 1f
    msr elr_el2, x9
    eret
1:
    mov x9, #(3 << 20)
    msr cpacr_el1, x9
    isb
    bl qk_rt_kmain
2:  wfe
    b 2b

    .section .text.vectors, "ax"
    .balign 2048
    .global vectors
vectors:
    .irp n, 0, 1, 2, 3, 4, 5, 6, 7
    .balign 128
    mov x0, #\n
    b kernel_trap
    .endr
    .balign 128
    b el0_sync
    .balign 128
    b el0_irq_entry
    .irp n, 10, 11, 12, 13, 14, 15
    .balign 128
    mov x0, #\n
    b kernel_trap
    .endr

    .macro save_frame
    msr tpidr_el1, x0
    adrp x0, FRAME
    add x0, x0, :lo12:FRAME
    str x1, [x0, #8]
    stp x2, x3, [x0, #16]
    stp x4, x5, [x0, #32]
    stp x6, x7, [x0, #48]
    stp x8, x9, [x0, #64]
    stp x10, x11, [x0, #80]
    stp x12, x13, [x0, #96]
    stp x14, x15, [x0, #112]
    stp x16, x17, [x0, #128]
    stp x18, x19, [x0, #144]
    stp x20, x21, [x0, #160]
    stp x22, x23, [x0, #176]
    stp x24, x25, [x0, #192]
    stp x26, x27, [x0, #208]
    stp x28, x29, [x0, #224]
    str x30, [x0, #240]
    mrs x1, tpidr_el1
    str x1, [x0]
    mrs x1, sp_el0
    str x1, [x0, #248]
    mrs x1, elr_el1
    str x1, [x0, #256]
    mrs x1, spsr_el1
    str x1, [x0, #264]
    stp q0, q1, [x0, #272]
    stp q2, q3, [x0, #304]
    stp q4, q5, [x0, #336]
    stp q6, q7, [x0, #368]
    stp q8, q9, [x0, #400]
    stp q10, q11, [x0, #432]
    stp q12, q13, [x0, #464]
    stp q14, q15, [x0, #496]
    stp q16, q17, [x0, #528]
    stp q18, q19, [x0, #560]
    stp q20, q21, [x0, #592]
    stp q22, q23, [x0, #624]
    stp q24, q25, [x0, #656]
    stp q26, q27, [x0, #688]
    stp q28, q29, [x0, #720]
    stp q30, q31, [x0, #752]
    mrs x1, fpcr
    str x1, [x0, #784]
    mrs x1, fpsr
    str x1, [x0, #792]
    mrs x1, tpidr_el0
    str x1, [x0, #800]
    .endm

el0_sync:
    save_frame
    bl el0_trap
    b back
el0_irq_entry:
    save_frame
    bl el0_irq
back:
    cbz x0, leave

resume:
    adrp x0, FRAME
    add x0, x0, :lo12:FRAME
    ldr x1, [x0, #248]
    msr sp_el0, x1
    ldr x1, [x0, #256]
    msr elr_el1, x1
    ldr x1, [x0, #264]
    msr spsr_el1, x1
    ldp q0, q1, [x0, #272]
    ldp q2, q3, [x0, #304]
    ldp q4, q5, [x0, #336]
    ldp q6, q7, [x0, #368]
    ldp q8, q9, [x0, #400]
    ldp q10, q11, [x0, #432]
    ldp q12, q13, [x0, #464]
    ldp q14, q15, [x0, #496]
    ldp q16, q17, [x0, #528]
    ldp q18, q19, [x0, #560]
    ldp q20, q21, [x0, #592]
    ldp q22, q23, [x0, #624]
    ldp q24, q25, [x0, #656]
    ldp q26, q27, [x0, #688]
    ldp q28, q29, [x0, #720]
    ldp q30, q31, [x0, #752]
    ldr x1, [x0, #784]
    msr fpcr, x1
    ldr x1, [x0, #792]
    msr fpsr, x1
    ldr x1, [x0, #800]
    msr tpidr_el0, x1
    ldp x2, x3, [x0, #16]
    ldp x4, x5, [x0, #32]
    ldp x6, x7, [x0, #48]
    ldp x8, x9, [x0, #64]
    ldp x10, x11, [x0, #80]
    ldp x12, x13, [x0, #96]
    ldp x14, x15, [x0, #112]
    ldp x16, x17, [x0, #128]
    ldp x18, x19, [x0, #144]
    ldp x20, x21, [x0, #160]
    ldp x22, x23, [x0, #176]
    ldp x24, x25, [x0, #192]
    ldp x26, x27, [x0, #208]
    ldp x28, x29, [x0, #224]
    ldr x30, [x0, #240]
    ldr x1, [x0, #8]
    ldr x0, [x0]
    eret

    .global run_user
run_user:
    sub sp, sp, #96
    stp x19, x20, [sp]
    stp x21, x22, [sp, #16]
    stp x23, x24, [sp, #32]
    stp x25, x26, [sp, #48]
    stp x27, x28, [sp, #64]
    stp x29, x30, [sp, #80]
    adrp x9, KERNEL_SP
    mov x10, sp
    str x10, [x9, :lo12:KERNEL_SP]
    b resume

leave:
    adrp x9, KERNEL_SP
    ldr x10, [x9, :lo12:KERNEL_SP]
    mov sp, x10
    ldp x19, x20, [sp]
    ldp x21, x22, [sp, #16]
    ldp x23, x24, [sp, #32]
    ldp x25, x26, [sp, #48]
    ldp x27, x28, [sp, #64]
    ldp x29, x30, [sp, #80]
    add sp, sp, #96
    ret
