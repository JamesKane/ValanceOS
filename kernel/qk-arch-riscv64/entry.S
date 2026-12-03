// SPDX-License-Identifier: BSD-2-Clause
// RISC-V 64 S-mode boot entry, trap vector, and U-mode context switch.

    .section .text.boot, "ax"
    .global _start
_start:
    csrci sstatus, 2
    csrw sie, zero
    csrw sscratch, zero
    // Enable FS=Initial (bits 14:13 = 01) so S-mode can save/restore U-mode FP regs.
    li t0, (1 << 13)
    csrs sstatus, t0
    ld sp, 96(a0)
    call qk_rt_kmain
1:  wfi
    j 1b

    .section .text.vectors, "ax"
    .balign 4
    .global rv_trap_entry
rv_trap_entry:
    csrrw t6, sscratch, t6
    beqz t6, rv_from_smode

    // Trapped from U-mode: t6 == &FRAME, sscratch == user's original t6 (x31).
    sd x1, 8(t6)
    sd x2, 16(t6)
    sd x3, 24(t6)
    sd x4, 32(t6)
    sd x5, 40(t6)
    sd x6, 48(t6)
    sd x7, 56(t6)
    sd x8, 64(t6)
    sd x9, 72(t6)
    sd x10, 80(t6)
    sd x11, 88(t6)
    sd x12, 96(t6)
    sd x13, 104(t6)
    sd x14, 112(t6)
    sd x15, 120(t6)
    sd x16, 128(t6)
    sd x17, 136(t6)
    sd x18, 144(t6)
    sd x19, 152(t6)
    sd x20, 160(t6)
    sd x21, 168(t6)
    sd x22, 176(t6)
    sd x23, 184(t6)
    sd x24, 192(t6)
    sd x25, 200(t6)
    sd x26, 208(t6)
    sd x27, 216(t6)
    sd x28, 224(t6)
    sd x29, 232(t6)
    sd x30, 240(t6)
    csrrw t0, sscratch, zero
    sd t0, 248(t6)

    csrr t0, sepc
    sd t0, 256(t6)
    csrr t0, sstatus
    sd t0, 264(t6)

    fsd f0, 272(t6)
    fsd f1, 280(t6)
    fsd f2, 288(t6)
    fsd f3, 296(t6)
    fsd f4, 304(t6)
    fsd f5, 312(t6)
    fsd f6, 320(t6)
    fsd f7, 328(t6)
    fsd f8, 336(t6)
    fsd f9, 344(t6)
    fsd f10, 352(t6)
    fsd f11, 360(t6)
    fsd f12, 368(t6)
    fsd f13, 376(t6)
    fsd f14, 384(t6)
    fsd f15, 392(t6)
    fsd f16, 400(t6)
    fsd f17, 408(t6)
    fsd f18, 416(t6)
    fsd f19, 424(t6)
    fsd f20, 432(t6)
    fsd f21, 440(t6)
    fsd f22, 448(t6)
    fsd f23, 456(t6)
    fsd f24, 464(t6)
    fsd f25, 472(t6)
    fsd f26, 480(t6)
    fsd f27, 488(t6)
    fsd f28, 496(t6)
    fsd f29, 504(t6)
    fsd f30, 512(t6)
    fsd f31, 520(t6)
    frcsr t0
    sd t0, 528(t6)

    la t0, KERNEL_SP
    ld sp, 0(t0)
    call rv_user_trap
    bnez a0, resume
    j leave

rv_from_smode:
    csrrw t6, sscratch, t6
    call rv_kernel_trap
1:  wfi
    j 1b

resume:
    la t6, FRAME
    ld t0, 256(t6)
    csrw sepc, t0
    ld t0, 264(t6)
    csrw sstatus, t0

    fld f0, 272(t6)
    fld f1, 280(t6)
    fld f2, 288(t6)
    fld f3, 296(t6)
    fld f4, 304(t6)
    fld f5, 312(t6)
    fld f6, 320(t6)
    fld f7, 328(t6)
    fld f8, 336(t6)
    fld f9, 344(t6)
    fld f10, 352(t6)
    fld f11, 360(t6)
    fld f12, 368(t6)
    fld f13, 376(t6)
    fld f14, 384(t6)
    fld f15, 392(t6)
    fld f16, 400(t6)
    fld f17, 408(t6)
    fld f18, 416(t6)
    fld f19, 424(t6)
    fld f20, 432(t6)
    fld f21, 440(t6)
    fld f22, 448(t6)
    fld f23, 456(t6)
    fld f24, 464(t6)
    fld f25, 472(t6)
    fld f26, 480(t6)
    fld f27, 488(t6)
    fld f28, 496(t6)
    fld f29, 504(t6)
    fld f30, 512(t6)
    fld f31, 520(t6)
    ld t0, 528(t6)
    fscsr t0

    csrw sscratch, t6
    ld x1, 8(t6)
    ld x2, 16(t6)
    ld x3, 24(t6)
    ld x4, 32(t6)
    ld x5, 40(t6)
    ld x6, 48(t6)
    ld x7, 56(t6)
    ld x8, 64(t6)
    ld x9, 72(t6)
    ld x10, 80(t6)
    ld x11, 88(t6)
    ld x12, 96(t6)
    ld x13, 104(t6)
    ld x14, 112(t6)
    ld x15, 120(t6)
    ld x16, 128(t6)
    ld x17, 136(t6)
    ld x18, 144(t6)
    ld x19, 152(t6)
    ld x20, 160(t6)
    ld x21, 168(t6)
    ld x22, 176(t6)
    ld x23, 184(t6)
    ld x24, 192(t6)
    ld x25, 200(t6)
    ld x26, 208(t6)
    ld x27, 216(t6)
    ld x28, 224(t6)
    ld x29, 232(t6)
    ld x30, 240(t6)
    ld x31, 248(t6)
    sret

    .global rv_run_user
rv_run_user:
    addi sp, sp, -112
    sd ra, 0(sp)
    sd s0, 8(sp)
    sd s1, 16(sp)
    sd s2, 24(sp)
    sd s3, 32(sp)
    sd s4, 40(sp)
    sd s5, 48(sp)
    sd s6, 56(sp)
    sd s7, 64(sp)
    sd s8, 72(sp)
    sd s9, 80(sp)
    sd s10, 88(sp)
    sd s11, 96(sp)
    la t0, KERNEL_SP
    sd sp, 0(t0)
    j resume

leave:
    la t0, KERNEL_SP
    ld sp, 0(t0)
    ld ra, 0(sp)
    ld s0, 8(sp)
    ld s1, 16(sp)
    ld s2, 24(sp)
    ld s3, 32(sp)
    ld s4, 40(sp)
    ld s5, 48(sp)
    ld s6, 56(sp)
    ld s7, 64(sp)
    ld s8, 72(sp)
    ld s9, 80(sp)
    ld s10, 88(sp)
    ld s11, 96(sp)
    addi sp, sp, 112
    ret
