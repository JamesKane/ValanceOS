//! Programs that try things they mustn't, one each, chosen by `--cfg probe="..."`.
//! `kernel/run.py` says what has to become of each. Anything that reaches the end
//! of an attack exits 99, which is the attack having worked.
#![no_std]
#![no_main]
#![allow(unexpected_cfgs, unused)]
use core::{arch::asm, panic::PanicInfo, ptr};

const SYS_DEBUG: u64 = 26;
const SYS_EXIT: u64 = 27;
const REFUSED: u64 = u64::MAX;
const KERNEL: u64 = 0x4800_0000;
const UART: u64 = 0x0900_0000;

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

#[cfg(not(any(probe = "dirty_regs", probe = "fresh_regs", probe = "call_keeps_regs")))]
#[unsafe(no_mangle)]
extern "C" fn _start() -> ! {
    #[cfg(any(probe = "hello", probe = "last"))]
    { say("hello from EL0"); exit(0) }

    #[cfg(probe = "bad_pointers")]
    {
        // The kernel reads these on a program's behalf, so it must look as EL0 would.
        let mine = "mine";
        let refused = [
            (KERNEL, 16), (KERNEL + 0x2000, 16), (UART, 4), (0, 8), (0x4000_0000, 8), (u64::MAX - 3, 8), (0x7fff_ffff_0000, 8),
            (mine.as_ptr() as u64, 4096 * 1024), (mine.as_ptr() as u64, u64::MAX),
        ];
        for (at, len) in refused { if call(SYS_DEBUG, at, len) != REFUSED { exit(1) } }
        if call(SYS_DEBUG, mine.as_ptr() as u64, 4) == REFUSED { exit(2) }
        exit(0)
    }
    #[cfg(probe = "unknown_call")]
    {
        for n in [0, 1, 2, 14, 25, 28, 1000, u64::MAX] { if call(n, 0, 0) != REFUSED { exit(1) } }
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
