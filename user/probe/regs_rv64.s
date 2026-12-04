// SPDX-License-Identifier: BSD-2-Clause
// RISC-V 64 register-preservation probe (parallel to user/probe/regs.s).
// Sets GPRs x1..x25, FP regs f0..f31, and fcsr to distinct per-probe values, then
// checks them repeatedly until the kernel has stopped it 20 times. A gap in the clock
// only says when to ask. A release kernel won't say, so there it runs for two seconds.
// Exits 0, or: 1 = GPR/sp lost, 2 = FP reg lost, 3 = fcsr lost.
//
// x26 = saved sp, x27/x28 = scratch, x29 = last time, x30 = when it began, or 0 where
// there's a count to ask for, x31 = gap threshold.
    .global _start
_start:
    // Is there a count of stops to ask for? The debug kernel has one. A release kernel
    // refuses, which leaves only the clock, and x30 says when this began.
    li a7, 1
    li a0, 0
    li a1, -1
    ecall
    li x30, 0
    li x27, -1
    bne a0, x27, 30f
    rdtime x30
30:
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
    bnez x30, 31f
    bltu x28, x31, 1b
    // A gap. Ask the kernel whether it was one, and how many there have been.
    li a7, 1
    li a0, 0
    li a1, -1
    ecall
    li x27, 20
    bgeu a0, x27, 32f
    li a0, (SEED + 10)
    li a1, (SEED + 11)
    li a7, (SEED + 17)
    j 1b
    // No count: run for two seconds of the 10 MHz timebase.
31: sub x28, x27, x30
    li x27, 20000000
    bltu x28, x27, 1b
32: li a0, 0
    j 19f
11: li a0, 1
    j 19f
12: li a0, 2
    j 19f
13: li a0, 3
19: li a7, 0
    ecall
20: j 20b
