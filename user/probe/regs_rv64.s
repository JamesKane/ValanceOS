// SPDX-License-Identifier: BSD-2-Clause
// RISC-V 64 register-preservation probe (parallel to user/probe/regs.s).
// Sets GPRs x1..x25, FP regs f0..f31, and fcsr to distinct per-probe values,
// then checks them repeatedly until 20 clock gaps have passed.
// Exits 0, or: 1 = GPR/sp lost, 2 = FP reg lost, 3 = fcsr lost.
//
// x26 = saved sp, x27/x28 = scratch, x29 = last time, x30 = gap count, x31 = gap threshold.
    .global _start
_start:
    mv x26, sp
    .irp n, 1,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25
    li x\n, (SEED + \n)
    .endr
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    li x27, (SEED + \n)
    fmv.d.x f\n, x27
    .endr
    li x27, FCSR_VAL
    fscsr x27
    // 10 MHz timebase >> 9 ~= 19,531 ticks (~2 ms)
    li x31, 20000
    rdtime x29
    li x30, 0
1:
    li x27, 4096
2:  addi x27, x27, -1
    bnez x27, 2b
    .irp n, 1,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25
    li x27, (SEED + \n)
    bne x\n, x27, 11f
    .endr
    bne sp, x26, 11f
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    fmv.x.d x27, f\n
    li x28, (SEED + \n)
    bne x27, x28, 12f
    .endr
    frcsr x27
    li x28, FCSR_VAL
    bne x27, x28, 13f
    rdtime x27
    sub x28, x27, x29
    mv x29, x27
    bltu x28, x31, 1b
    addi x30, x30, 1
    li x28, 20
    bltu x30, x28, 1b
    li a0, 0
    j 19f
11: li a0, 1
    j 19f
12: li a0, 2
    j 19f
13: li a0, 3
19: li a7, 0
    ecall
20: j 20b
