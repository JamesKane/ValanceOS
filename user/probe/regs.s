// Sets everything a program owns, then checks it over and over until the kernel has
// stopped it 20 times. Most of its time is in the loop that holds the flags, and the
// rest is the checks, so it's stopped where it's watching. A gap in the clock only
// says when to ask: the debug kernel's count is what ends the loop, and
// `kernel/run.py` holds it to that. A release kernel won't say, so there it runs for
// two seconds, and nothing is made of how often it was stopped.
//
// Exits 0, or says what was lost: 1 a general register or sp, 2 a vector register,
// 3 tpidr_el0, 4 fpcr, 5 fpsr, 6 the flags.
//
// x25 is the gap, x26 the stack, x27 and x28 scratch, x29 the last time, x30
// when it began, or 0 where there's a count to ask for.
    .global _start
_start:
    // Is there a count of stops to ask for? The debug kernel has one. A release kernel
    // refuses, which leaves only the clock, and x30 says when this began.
    mov x8, #1
    mov x0, #0
    mov x1, #-1
    svc #0
    mov x30, #0
    cmn x0, #1
    b.ne 20f
    mrs x30, cntvct_el0
20:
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
    cbnz x30, 21f
    cmp x28, x25
    b.ls 1b
    // A gap. Ask the kernel whether it was one, and how many there have been.
    mov x8, #1
    mov x0, #0
    mov x1, #-1
    svc #0
    cmp x0, #20
    b.hs 22f
    mov x0, #(SEED + 0)
    mov x1, #(SEED + 1)
    mov x8, #(SEED + 8)
    b 1b
    // No count: run for two seconds. x25 is the frequency >> 9.
21: sub x28, x27, x30
    lsr x28, x28, #10
    cmp x28, x25
    b.ls 1b
22: mov x0, #0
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
19: mov x8, #0
    svc #0
