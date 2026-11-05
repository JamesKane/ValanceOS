// Sets everything a program owns, then checks it over and over until it's seen 20
// gaps in time long enough to have been stopped. Most of its time is in the loop that
// holds the flags, and the rest is the checks, so it's stopped where it's watching.
// A gap only ends the loop: it doesn't prove a stop, and `kernel/run.py` counts those.
//
// Exits 0, or says what was lost: 1 a general register or sp, 2 a vector register,
// 3 tpidr_el0, 4 fpcr, 5 fpsr, 6 the flags.
//
// x25 is the gap, x26 the stack, x27 and x28 scratch, x29 the last time, x30 the count.
    .global _start
_start:
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24
    mov x\n, #(SEED + \n)
    .endr
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    mov x27, #(SEED + \n)
    dup v\n\().2d, x27
    .endr
    mov x27, #SEED
    msr tpidr_el0, x27
    mov x27, #FPMODE
    msr fpcr, x27
    mov x27, #FPSTATUS
    msr fpsr, x27
    mov x26, sp
    mrs x25, cntfrq_el0
    lsr x25, x25, #9
    mrs x29, cntvct_el0
    mov x30, #0
1:
    mov x27, #(FLAGS << 28)
    msr nzcv, x27
    mov x27, #4096
2:  sub x27, x27, #1
    cbnz x27, 2b
    mrs x27, nzcv
    mov x28, #(FLAGS << 28)
    cmp x27, x28
    b.ne 16f
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24
    cmp x\n, #(SEED + \n)
    b.ne 11f
    .endr
    mov x27, sp
    cmp x27, x26
    b.ne 11f
    mrs x27, cntfrq_el0
    lsr x27, x27, #9
    cmp x27, x25
    b.ne 11f
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    mov x27, v\n\().d[0]
    cmp x27, #(SEED + \n)
    b.ne 12f
    mov x27, v\n\().d[1]
    cmp x27, #(SEED + \n)
    b.ne 12f
    .endr
    mrs x27, tpidr_el0
    cmp x27, #SEED
    b.ne 13f
    mrs x27, fpcr
    mov x28, #FPMODE
    cmp x27, x28
    b.ne 14f
    mrs x27, fpsr
    mov x28, #FPSTATUS
    cmp x27, x28
    b.ne 15f
    mrs x27, cntvct_el0
    sub x28, x27, x29
    mov x29, x27
    cmp x28, x25
    cinc x30, x30, hi
    cmp x30, #20
    b.lo 1b
    mov x0, #0
    b 19f
11: mov x0, #1
    b 19f
12: mov x0, #2
    b 19f
13: mov x0, #3
    b 19f
14: mov x0, #4
    b 19f
15: mov x0, #5
    b 19f
16: mov x0, #6
19: mov x8, #27
    svc #0
