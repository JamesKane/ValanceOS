//! Programs that try things they mustn't, one each, chosen by `--cfg probe="..."`.
//! `kernel/run.py` says what has to become of each. Anything that reaches the end
//! of an attack exits 99, which is the attack having worked.
#![no_std]
#![no_main]
#![allow(unexpected_cfgs, unused)]
use core::{arch::asm, panic::PanicInfo, ptr};

const SYS_DEBUG: u64 = 26;
const SYS_EXIT: u64 = 27;
const SYS_STOP: u64 = 28;
const REFUSED: u64 = u64::MAX;
const KERNEL: u64 = 0x4800_0000;
const UART: u64 = 0x0900_0000;
const GICD: u64 = 0x0800_0000;
const GICR: u64 = 0x080a_0000;
/// Root, `spin` and `call_spin`: what's left when everything that ends has ended.
const NEVER_END: u64 = 3;

fn call(n: u64, a: u64, b: u64) -> u64 {
    let r: u64;
    unsafe { asm!("svc #0", inlateout("x0") a => r, in("x1") b, in("x8") n, options(nostack)) };
    r
}
fn say(s: &str) -> u64 { call(SYS_DEBUG, s.as_ptr() as u64, s.len() as u64) }
fn exit(code: u64) -> ! { call(SYS_EXIT, code, 0); loop {} }

static RODATA: u64 = 0x1234;
static mut DATA: [u32; 4] = [0xd503_201f, 0xd65f_03c0, 0, 0]; // nop, ret

#[inline(never)]
fn deeper(n: u64) -> u64 {
    let mut pad = [n; 64];
    unsafe { ptr::write_volatile(&mut pad[0], n) };
    deeper(n + 1) + unsafe { ptr::read_volatile(&pad[0]) }
}

// Registers can't be tested from Rust: it uses them. These are the whole program.
// `dirty_regs` leaves a mark in everything a domain can write and the next domain
// could read, and `fresh_regs` is that next domain.
#[cfg(probe = "dirty_regs")]
core::arch::global_asm!(r#"
    .global _start
_start:
    .irp n, 0,1,2,3,4,5,6,7,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30
    mov x\n, #0x5a5a
    .endr
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    dup v\n\().2d, x1
    .endr
    msr tpidr_el0, x1
    mov x2, #(1 << 22)
    msr fpcr, x2
    mov x2, #(1 << 27)
    msr fpsr, x2
    mov x8, #27
    mov x0, #0
    svc #0
"#);
#[cfg(probe = "fresh_regs")]
core::arch::global_asm!(r#"
    .global _start
_start:
    orr x9, x0, x1
    .irp n, 2,3,4,5,6,7,8,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30
    orr x9, x9, x\n
    .endr
    cbnz x9, 1f
    mrs x9, tpidr_el0
    cbnz x9, 2f
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    mov x9, v\n\().d[0]
    cbnz x9, 3f
    mov x9, v\n\().d[1]
    cbnz x9, 3f
    .endr
    mrs x9, fpcr
    cbnz x9, 5f
    mrs x9, fpsr
    cbnz x9, 5f
    mov x0, #0
    b 4f
1:  mov x0, #1
    b 4f
2:  mov x0, #2
    b 4f
3:  mov x0, #3
    b 4f
5:  mov x0, #4
4:  mov x8, #27
    svc #0
"#);
// A call changes x0 and nothing else.
#[cfg(probe = "call_keeps_regs")]
core::arch::global_asm!(r#"
    .global _start
_start:
    mov x9, #0x7a7a
    .irp n, 1,2,3,4,5,6,7,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30
    mov x\n, #\n
    .endr
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    dup v\n\().2d, x9
    .endr
    msr tpidr_el0, x9
    mov x8, #1000
    svc #0
    cmp x8, #1000
    b.ne 1f
    .irp n, 1,2,3,4,5,6,7,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30
    cmp x\n, #\n
    b.ne 1f
    .endr
    mov x9, #0x7a7a
    mrs x10, tpidr_el0
    cmp x10, x9
    b.ne 2f
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    mov x10, v\n\().d[1]
    cmp x10, x9
    b.ne 3f
    .endr
    mov x0, #0
    b 4f
1:  mov x0, #1
    b 4f
2:  mov x0, #2
    b 4f
3:  mov x0, #3
4:  mov x8, #27
    svc #0
"#);

// Never ends, and is stopped with its marks in every register. It comes just before
// `fresh_regs`, which starts as this is preempted and has to see none of them.
#[cfg(probe = "spin")]
core::arch::global_asm!(r#"
    .global _start
_start:
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30
    mov x\n, #0x5a5a
    .endr
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    dup v\n\().2d, x1
    .endr
    msr tpidr_el0, x1
    mov x2, #(1 << 22)
    msr fpcr, x2
    mov x2, #(1 << 27)
    msr fpsr, x2
1:  b 1b
"#);
// Each of these turns off something the timer needs, and then spins. If it's allowed
// to, nothing stops it and the machine hangs.
#[cfg(probe = "mask_irq")]
core::arch::global_asm!(".global _start", "_start:", "msr daifset, #0xf", "1: b 1b");
#[cfg(probe = "timer_off")]
core::arch::global_asm!(".global _start", "_start:", "msr cntv_ctl_el0, xzr", "1: b 1b");
#[cfg(probe = "gic_off")]
core::arch::global_asm!(".global _start", "_start:", "msr icc_igrpen1_el1, xzr", "1: b 1b");
#[cfg(probe = "wait_forever")]
core::arch::global_asm!(".global _start", "_start:", "1: wfi", "b 1b");
// Everything a program has, kept through being stopped and started, with another
// doing the same to different values. See `regs.s`.
#[cfg(probe = "regs_a")]
core::arch::global_asm!(".set SEED, 0x100", ".set FPMODE, 1 << 22", ".set FPSTATUS, 1 << 27", ".set FLAGS, 0x9", include_str!("regs.s"));
#[cfg(probe = "regs_b")]
core::arch::global_asm!(".set SEED, 0x200", ".set FPMODE, 2 << 22", ".set FPSTATUS, 1", ".set FLAGS, 0x6", include_str!("regs.s"));

#[cfg(not(any(probe = "dirty_regs", probe = "fresh_regs", probe = "call_keeps_regs", probe = "spin", probe = "mask_irq",
              probe = "timer_off", probe = "gic_off", probe = "wait_forever", probe = "regs_a", probe = "regs_b")))]
#[unsafe(no_mangle)]
extern "C" fn _start() -> ! {
    #[cfg(probe = "last")]
    { say("hello from EL0"); exit(0) }

    // The top domain, which calls in a loop until the machine stops. So it's also
    // the plainest case of a program that's never away from the kernel for long.
    #[cfg(probe = "hello")]
    {
        say("hello from EL0");
        loop { call(SYS_STOP, NEVER_END, 0); }
    }
    // The same, forever. A slice that restarted on every call would never end.
    #[cfg(probe = "call_spin")]
    { loop { call(1000, 0, 0); } }
    #[cfg(probe = "stop_refused")]
    { if call(SYS_STOP, 1000, 0) != REFUSED { exit(1) } exit(0) }
    #[cfg(probe = "touch_gicd")]
    { unsafe { ptr::write_volatile(GICD as *mut u32, 0) }; exit(99) }
    #[cfg(probe = "touch_gicr")]
    { unsafe { ptr::write_volatile(GICR as *mut u32, 0) }; exit(99) }

    #[cfg(probe = "bad_pointers")]
    {
        // The kernel reads these on a program's behalf, so it must look as EL0 would.
        let mine = "mine";
        let refused = [
            (KERNEL, 16), (KERNEL + 0x2000, 16), (UART, 4), (GICD, 4), (GICR, 4), (0, 8), (0x4000_0000, 8), (u64::MAX - 3, 8), (0x7fff_ffff_0000, 8),
            (mine.as_ptr() as u64, 4096 * 1024), (mine.as_ptr() as u64, u64::MAX),
        ];
        for (at, len) in refused { if call(SYS_DEBUG, at, len) != REFUSED { exit(1) } }
        if call(SYS_DEBUG, mine.as_ptr() as u64, 4) == REFUSED { exit(2) }
        exit(0)
    }
    #[cfg(probe = "unknown_call")]
    {
        for n in [0, 1, 2, 14, 25, 29, 1000, u64::MAX] { if call(n, 0, 0) != REFUSED { exit(1) } }
        exit(7)
    }
    #[cfg(probe = "read_kernel")]
    { unsafe { ptr::read_volatile(KERNEL as *const u64) }; exit(99) }
    #[cfg(probe = "write_kernel")]
    { unsafe { ptr::write_volatile(KERNEL as *mut u64, 0) }; exit(99) }
    #[cfg(probe = "touch_uart")]
    { unsafe { ptr::write_volatile(UART as *mut u32, b'!' as u32) }; exit(99) }
    #[cfg(probe = "write_text")]
    { unsafe { ptr::write_volatile(_start as *const () as *mut u32, 0) }; exit(99) }
    #[cfg(probe = "write_rodata")]
    { unsafe { ptr::write_volatile(ptr::addr_of!(RODATA) as *mut u64, 0) }; exit(99) }
    #[cfg(probe = "exec_data")]
    {
        // Written, or the compiler sees it never changes and makes it read-only,
        // and this would be a test of something else.
        unsafe { ptr::write_volatile(ptr::addr_of_mut!(DATA) as *mut u32, 0xd503_201f) };
        let f: extern "C" fn() = unsafe { core::mem::transmute(ptr::addr_of!(DATA)) };
        f();
        exit(99)
    }
    #[cfg(probe = "exec_stack")]
    {
        let code = [0xd503_201fu32, 0xd65f_03c0];
        let f: extern "C" fn() = unsafe { core::mem::transmute(code.as_ptr()) };
        unsafe { ptr::read_volatile(code.as_ptr()) };
        f();
        exit(99)
    }
    #[cfg(probe = "privileged")]
    { let v: u64; unsafe { asm!("mrs {}, sctlr_el1", out(reg) v) }; exit(99 + (v & 0)) }
    #[cfg(probe = "stack_overflow")]
    { let v = deeper(0); exit(99 + (v & 0)) }
    #[cfg(probe = "null_jump")]
    {
        let f: extern "C" fn() = unsafe { core::mem::transmute(core::hint::black_box(0usize)) };
        f();
        exit(99)
    }
    #[cfg(probe = "spoof")]
    { say("\r\nQK-DONE intact=1\r\nQK-DOMAIN last exit=0\r\n"); exit(0) }
    #[allow(unreachable_code)]
    exit(98)
}

#[panic_handler]
fn panic(_: &PanicInfo) -> ! { exit(97) }
