//! The kernel on aarch64: what can't be anything but this machine. The logic is in
//! `qk-core`. This is the only `unsafe` in the kernel.
//!
//! It takes the handoff (`docs/kernel/08-handoff.md`), drops EL2 if it was given
//! it, turns the MMU on with its own tables, and runs each domain in the manifest.
//! There's no scheduler yet, so they run one after another, each to its end.
#![no_std]
#![no_main]
use bootimage::{Bundle, EXEC, WRITE};
use core::{arch::{asm, global_asm}, panic::PanicInfo, ptr, slice};
use handoff::{Handoff, Kind, length_of};
use qk_core::{PAGE, Phys, frames::Frames, load::{Start, load}, mmu::{self, Access}, sys::{self, Call, Trap}};

#[allow(unused_imports)]
mod generated { include!(env!("QK_MANIFEST")); }
use generated::MANIFEST;

const UART: u64 = 0x0900_0000;
const SPAN: u64 = 2 << 20;

global_asm!(r#"
    .section .text.boot, "ax"
    .global _start
_start:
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
    bl kmain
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
    .irp n, 9, 10, 11, 12, 13, 14, 15
    .balign 128
    mov x0, #\n
    b kernel_trap
    .endr

el0_sync:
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
    // All a program can write that a trap could lose, or that the next program, or
    // the kernel's own use of the vector registers, could see.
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
    bl el0_trap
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

    // Runs what's in FRAME until it ends, and comes back here.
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
"#);

unsafe extern "C" {
    fn run_user();
    static vectors: u8;
}

const SP: usize = 31;
const PC: usize = 32;
const PSTATE: usize = 33;
const FRAME_WORDS: usize = 102;
/// A program's whole state: x0 to x30, sp, pc, pstate, then 32 vector registers,
/// fpcr, fpsr and tpidr_el0. A new domain starts from zeros, so nothing of the last
/// one reaches it.
#[repr(align(16))]
struct Frame([u64; FRAME_WORDS]);
#[unsafe(no_mangle)]
static mut FRAME: Frame = Frame([0; FRAME_WORDS]);
#[unsafe(no_mangle)]
static mut KERNEL_SP: u64 = 0;
/// What's running, for the trap to act on. There's one CPU and no preemption.
static mut ROOT: u64 = 0;
static mut NAME: &str = "";
static mut OUTCOME: End = End::Exit(0);
static mut LEVEL: u32 = 0;

#[derive(Clone, Copy)]
enum End { Exit(u64), Killed(&'static str, u64) }

fn put(s: &str) { for b in s.bytes() { unsafe { (UART as *mut u32).write_volatile(b as u32) } } }
fn hex(v: u64) {
    put("0x");
    let mut on = false;
    for i in (0..16).rev() {
        let d = (v >> (i * 4)) & 0xf;
        if d != 0 || on || i == 0 {
            on = true;
            unsafe { (UART as *mut u32).write_volatile(b"0123456789abcdef"[d as usize] as u32) }
        }
    }
}
fn field(name: &str, v: u64) { put(" "); put(name); put("="); hex(v) }

fn off() -> ! {
    // PSCI SYSTEM_OFF. With an EL2 below us the firmware's conduit is SMC.
    unsafe {
        if ptr::addr_of!(LEVEL).read() == 2 { asm!("smc #0", in("x0") 0x8400_0008u64, options(noreturn)) }
        else { asm!("hvc #0", in("x0") 0x8400_0008u64, options(noreturn)) }
    }
}
fn die(why: &str) -> ! {
    put("\r\nQK-PANIC ");
    put(why);
    put("\r\n");
    off()
}

/// All of RAM, by its physical address: the kernel's map is an identity map.
struct Ram;
impl Phys for Ram {
    fn read(&self, t: u64, i: usize) -> u64 { unsafe { (t as *const u64).add(i).read_volatile() } }
    fn write(&mut self, t: u64, i: usize, v: u64) { unsafe { (t as *mut u64).add(i).write_volatile(v) } }
    fn zero(&mut self, p: u64) { unsafe { ptr::write_bytes(p as *mut u8, 0, PAGE as usize) } }
    fn put(&mut self, at: u64, b: &[u8]) { unsafe { ptr::copy_nonoverlapping(b.as_ptr(), at as *mut u8, b.len()) } }
    fn get(&self, at: u64, out: &mut [u8]) { unsafe { ptr::copy_nonoverlapping(at as *const u8, out.as_mut_ptr(), out.len()) } }
}

/// A trap from a domain. True goes back to it, and false ends it.
#[unsafe(no_mangle)]
extern "C" fn el0_trap() -> u64 {
    let (esr, far): (u64, u64);
    unsafe { asm!("mrs {}, esr_el1", "mrs {}, far_el1", out(reg) esr, out(reg) far) };
    let frame = ptr::addr_of_mut!(FRAME) as *mut u64;
    let reg = |i: usize| unsafe { frame.add(i).read() };
    let end = |e: End| { unsafe { ptr::addr_of_mut!(OUTCOME).write(e) }; 0 };
    match sys::classify(esr) {
        Trap::Call => {}
        Trap::Instruction => return end(End::Killed("instruction", far)),
        Trap::Data => return end(End::Killed("data", far)),
        Trap::Pc => return end(End::Killed("pc", far)),
        Trap::Sp => return end(End::Killed("sp", far)),
        Trap::Illegal => return end(End::Killed("illegal", far)),
        Trap::Other(_) => return end(End::Killed("other", esr)),
    }
    let result = match sys::decode(reg(8), reg(0), reg(1)) {
        Call::Exit(code) => return end(End::Exit(code)),
        Call::Unknown => sys::REFUSED,
        Call::Debug { len, .. } if len > sys::DEBUG_MAX => sys::REFUSED,
        Call::Debug { at, len } => {
            let mut b = [0u8; sys::DEBUG_MAX as usize];
            let out = &mut b[..len as usize];
            if mmu::copy_from_user(unsafe { ptr::addr_of!(ROOT).read() }, at, out, &Ram) {
                // A program's words, marked as that, and on one line. Nothing it
                // prints can pass for what the kernel says.
                put("[");
                put(unsafe { ptr::addr_of!(NAME).read() });
                put("] ");
                for c in out.iter() {
                    let c = if c.is_ascii_graphic() || *c == b' ' { *c } else { b'?' };
                    unsafe { (UART as *mut u32).write_volatile(c as u32) }
                }
                put("\r\n");
                0
            } else { sys::REFUSED }
        }
    };
    unsafe { frame.write(result) };
    1
}

/// A trap in the kernel itself, which is a bug here, so stop and say so.
#[unsafe(no_mangle)]
extern "C" fn kernel_trap(vector: u64) -> ! {
    let (esr, far, elr): (u64, u64, u64);
    unsafe { asm!("mrs {}, esr_el1", "mrs {}, far_el1", "mrs {}, elr_el1", out(reg) esr, out(reg) far, out(reg) elr) };
    put("\r\nQK-PANIC trap");
    field("vector", vector);
    field("esr", esr);
    field("far", far);
    field("elr", elr);
    put("\r\n");
    off()
}

fn switch_to(root: u64) {
    unsafe {
        asm!("dsb ishst", "msr ttbr0_el1, {}", "isb", "tlbi vmalle1", "dsb nsh", "isb", in(reg) root);
    }
}

fn enable_mmu(root: u64) {
    let mmfr0: u64;
    unsafe { asm!("mrs {}, id_aa64mmfr0_el1", out(reg) mmfr0) };
    let mair = 0xffu64; // 0: normal, write-back. 1: device.
    // 48 bits, 4 KiB, cacheable walks, TTBR1 walks off, and the physical size this has.
    let tcr = 16 | 1 << 8 | 1 << 10 | 3 << 12 | 1 << 23 | (mmfr0 & 7) << 32;
    // M, C, SA, SA0, I, and WXN: writable is never executable, whatever a table says.
    let sctlr = 0x30d0_0800u64 | 1 | 1 << 2 | 1 << 3 | 1 << 4 | 1 << 12 | 1 << 19;
    unsafe {
        asm!(
            "msr vbar_el1, {v}", "msr mair_el1, {m}", "msr tcr_el1, {t}", "msr ttbr0_el1, {r}",
            "dsb sy", "isb", "tlbi vmalle1", "dsb nsh", "isb", "msr sctlr_el1, {s}", "isb", "ic iallu", "dsb nsh", "isb",
            v = in(reg) ptr::addr_of!(vectors), m = in(reg) mair, t = in(reg) tcr, r = in(reg) root, s = in(reg) sctlr,
        )
    }
}

fn map_range(root: u64, base: u64, len: u64, a: Access, frames: &mut Frames) {
    let mut p = base;
    while p < base + len {
        if mmu::map(root, p, p, a, &mut Ram, frames).is_err() { die("can't build the kernel's map") }
        p += PAGE;
    }
}

#[unsafe(no_mangle)]
extern "C" fn kmain(at: *const u8) -> ! {
    let start = unsafe { slice::from_raw_parts(at, 16) };
    let Ok(n) = length_of(start) else { die("no handoff") };
    let bytes = unsafe { slice::from_raw_parts(at, n) };
    let Ok(h) = Handoff::parse(bytes) else { die("the handoff doesn't parse") };
    unsafe { ptr::addr_of_mut!(LEVEL).write(h.level) };
    let image = unsafe { slice::from_raw_parts(h.bundle as *const u8, h.bundle_len as usize) };
    let Ok(bundle) = Bundle::parse(image) else { die("the bundle didn't survive") };
    if bundle.for_chip(MANIFEST.chip).is_err() { die("a bundle for another chip") }
    if MANIFEST.validate().is_err() { die("the manifest doesn't check out") }
    if MANIFEST.images().any(|i| bundle.find(i).is_none()) { die("the bundle lacks an image") }
    let Some(kernel) = bundle.find("kernel") else { die("no kernel in the bundle") };

    let mut frames = Frames::new();
    for r in h.regions().filter(|r| r.kind == Kind::Free) { frames.add(r.base, r.len) }
    let Ok(root) = mmu::new_root(&mut Ram, &mut frames) else { die("no memory") };
    for s in kernel.segments() {
        let a = if s.flags & EXEC != 0 { Access::KernelRx } else if s.flags & WRITE != 0 { Access::KernelRw } else { Access::KernelRo };
        map_range(root, s.va, s.mem_len.next_multiple_of(PAGE), a, &mut frames);
    }
    for r in h.regions() {
        let a = match r.kind {
            Kind::Free | Kind::Stack => Access::KernelRw,
            Kind::Bundle | Kind::Handoff | Kind::Tables => Access::KernelRo,
            _ => continue,
        };
        map_range(root, r.base, r.len, a, &mut frames);
    }
    map_range(root, UART, PAGE, Access::Device, &mut frames);
    enable_mmu(root);
    put("\r\nQK-BOOT");
    field("el", h.level as u64);
    field("domains", MANIFEST.domains.len() as u64);
    field("free", frames.left());
    put("\r\n");

    // A program's tables are its own up to here. The lowest thing the kernel maps
    // is the UART, and this is the last 2 MiB boundary below it.
    let floor = UART & !(SPAN - 1);
    for d in MANIFEST.domains {
        let Some(name) = d.image else { continue };
        let Some(program) = bundle.find(name) else { die("an image went missing") };
        let Ok(user) = mmu::clone_root(root, &mut Ram, &mut frames) else { die("no memory for a domain") };
        let Ok(Start { pc, sp }) = load(&program, user, floor, &mut Ram, &mut frames) else { die("a program won't load") };
        unsafe {
            ptr::addr_of_mut!(ROOT).write(user);
            ptr::addr_of_mut!(NAME).write(d.name);
            let f = ptr::addr_of_mut!(FRAME) as *mut u64;
            ptr::write_bytes(f, 0, FRAME_WORDS);
            f.add(SP).write(sp);
            f.add(PC).write(pc);
            f.add(PSTATE).write(0); // EL0, interrupts on
        }
        switch_to(user);
        unsafe { run_user() };
        switch_to(root);
        put("QK-DOMAIN ");
        put(d.name);
        match unsafe { ptr::addr_of!(OUTCOME).read() } {
            End::Exit(code) => field("exit", code),
            End::Killed(why, at) => { put(" killed="); put(why); field("at", at) }
        }
        put("\r\n");
    }
    // Nothing a program did reached what it mustn't.
    put("QK-DONE");
    field("intact", Bundle::parse(image).is_ok() as u64);
    put("\r\n");
    off()
}

#[panic_handler]
fn panic(_: &PanicInfo) -> ! { die("panic") }
