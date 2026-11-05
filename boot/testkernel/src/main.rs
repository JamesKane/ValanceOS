//! Not the kernel: what proves the handoff, standing where it will stand. It
//! checks everything it was promised and says what it found on the serial
//! port of QEMU's `virt`, then turns the machine off.
#![no_std]
#![no_main]
use bootimage::Bundle;
use core::{arch::{asm, global_asm}, panic::PanicInfo, ptr, slice};
use handoff::{Handoff, Kind, length_of};

const UART: *mut u32 = 0x0900_0000 as *mut u32;

// `sp` comes from the handoff, because nothing else here can be trusted yet.
global_asm!("
    .global _start
    _start:
        ldr x1, [x0, #96]
        mov sp, x1
        bl kmain
    1:  wfe
        b 1b
");

fn put(s: &str) { for b in s.bytes() { unsafe { UART.write_volatile(b as u32) } } }
fn hex(v: u64) {
    put("0x");
    let mut started = false;
    for i in (0..16).rev() {
        let d = (v >> (i * 4)) & 0xf;
        if d != 0 || started || i == 0 {
            started = true;
            unsafe { UART.write_volatile(b"0123456789abcdef"[d as usize] as u32) }
        }
    }
}
fn field(name: &str, v: u64) { put(" "); put(name); put("="); hex(v) }

fn off(level: u64) -> ! {
    // PSCI SYSTEM_OFF. Below EL2 the call goes to the hypervisor's level.
    unsafe {
        if level == 2 { asm!("smc #0", in("x0") 0x8400_0008u64, options(noreturn)) }
        else { asm!("hvc #0", in("x0") 0x8400_0008u64, options(noreturn)) }
    }
}

fn fail(why: &str, level: u64) -> ! {
    put("\r\nVALANCE-FAIL ");
    put(why);
    put("\r\n");
    off(level)
}

// Initial data and zeroed memory: both have to be as the image said.
static mut DATA: u64 = 0x1234_5678_9abc_def0;
static mut ZEROS: [u64; 8192] = [0; 8192];

#[unsafe(no_mangle)]
extern "C" fn kmain(at: *const u8) -> ! {
    let el: u64;
    let sctlr: u64;
    let daif: u64;
    unsafe {
        asm!("mrs {}, CurrentEL", out(reg) el);
        let e = (el >> 2) & 3;
        if e == 2 { asm!("mrs {}, sctlr_el2", out(reg) sctlr) } else { asm!("mrs {}, sctlr_el1", out(reg) sctlr) }
        asm!("mrs {}, daif", out(reg) daif);
    }
    let level = (el >> 2) & 3;
    put("\r\nVALANCE-KERNEL");
    if sctlr & 1 != 0 { fail("the MMU is on", level) }
    if sctlr & 4 != 0 { fail("the data cache is on", level) }
    if daif & 0x3c0 != 0x3c0 { fail("interrupts aren't masked", level) }
    if unsafe { ptr::addr_of!(DATA).read_volatile() } != 0x1234_5678_9abc_def0 { fail("initial data is wrong", level) }
    // Volatile, or the compiler sees nothing writes this and answers for it.
    let zeros = ptr::addr_of!(ZEROS) as *const u64;
    if (0..8192).any(|i| unsafe { zeros.add(i).read_volatile() } != 0) { fail("bss isn't zero", level) }

    let start = unsafe { slice::from_raw_parts(at, 16) };
    let Ok(n) = length_of(start) else { fail("no handoff", level) };
    let bytes = unsafe { slice::from_raw_parts(at, n) };
    let h = match Handoff::parse(bytes) { Ok(h) => h, Err(_) => fail("the handoff doesn't parse", level) };
    if h.level as u64 != level { fail("the handoff has the wrong EL", level) }
    let sp: u64;
    unsafe { asm!("mov {}, sp", out(reg) sp) };
    let stack = h.regions().find(|r| r.kind == Kind::Stack).unwrap();
    if sp < stack.base || sp >= stack.end() { fail("not on the promised stack", level) }
    let me = kmain as *const () as u64;
    if !h.regions().any(|r| r.kind == Kind::Kernel && me >= r.base && me < r.end()) { fail("not in a Kernel region", level) }

    // The bundle survived the journey, digest and all.
    let image = unsafe { slice::from_raw_parts(h.bundle as *const u8, h.bundle_len as usize) };
    let b = match Bundle::parse(image) { Ok(b) => b, Err(_) => fail("the bundle didn't survive", level) };
    if b.for_chip("virt").is_err() { fail("the wrong chip", level) }
    if b.find("kernel").is_none() { fail("no kernel in the bundle", level) }

    // Every Free page can be written: nothing the kernel needs is in one. A
    // sample of each region, first and last page, is what can be afforded here.
    let (mut free, mut regions) = (0u64, 0u64);
    for r in h.regions() {
        regions += 1;
        if r.kind != Kind::Free { continue }
        free += r.len;
        for p in [r.base, r.end() - 4096] {
            unsafe {
                (p as *mut u64).write_volatile(0xfeed_face_cafe_beef);
                if (p as *const u64).read_volatile() != 0xfeed_face_cafe_beef { fail("free memory won't hold a value", level) }
            }
        }
    }
    // And that didn't touch what must survive.
    if Bundle::parse(image).is_err() { fail("free memory overlapped the bundle", level) }
    if Handoff::parse(bytes).is_err() { fail("free memory overlapped the handoff", level) }

    // At EL2 with E2H set, the EL1 names reach the EL2 registers, so which of the
    // two this was decides what a pass at EL2 proves.
    let mut e2h = 0u64;
    if level == 2 {
        let hcr: u64;
        unsafe { asm!("mrs {}, hcr_el2", out(reg) hcr) };
        e2h = (hcr >> 34) & 1;
    }
    let runtime: u64 = h.regions().filter(|r| r.kind == Kind::Runtime).map(|r| r.len).sum();

    field("el", level);
    field("e2h", e2h);
    field("runtime", runtime);
    field("entropy", h.entropy as u64);
    field("strong", h.strong() as u64);
    field("regions", regions);
    field("free", free);
    field("rsdp", h.rsdp);
    field("dtb", h.dtb);
    put(" seed=");
    for b in h.seed { for d in [b >> 4, b & 15] { unsafe { UART.write_volatile(b"0123456789abcdef"[d as usize] as u32) } } }
    put("\r\nVALANCE-OK\r\n");
    off(level)
}

#[panic_handler]
fn panic(_: &PanicInfo) -> ! { put("\r\nVALANCE-FAIL panic\r\n"); loop { core::hint::spin_loop() } }
