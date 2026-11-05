//! A fake kernel, for running the structure on the host. It keeps the one
//! rule that matters here: a window access after release is a page fault.
use std::{cell::RefCell, vec::Vec, string::String, format};
pub struct Sim { pub mapped: bool, pub script: Vec<u64>, pub log: Vec<String>, pub status: u32, pub regs: Vec<(usize, u32)>, pub slot: u64, pub fail_calls: u32, pub pass_first: u32 }
std::thread_local! {
    pub static SIM: RefCell<Sim> = RefCell::new(Sim { mapped: false, script: Vec::new(), log: Vec::new(), status: 3, regs: Vec::new(), slot: 100, fail_calls: 0, pass_first: 0 });
}
pub unsafe fn read32<const OFF: usize>(base: usize) -> u32 {
    let a = base + OFF;
    SIM.with_borrow_mut(|s| {
        assert!(s.mapped, "page fault: read {a:#x} with no lease");
        s.log.push(format!("read  {a:#x}"));
        s.regs.iter().find(|r| r.0 == OFF).map_or(s.status, |r| r.1)
    })
}
pub unsafe fn write32<const OFF: usize>(base: usize, v: u32) {
    let a = base + OFF;
    SIM.with_borrow_mut(|s| {
        assert!(s.mapped, "page fault: write {a:#x} with no lease");
        s.log.push(format!("write {a:#x} = {v}"));
        // A DPU's GCU_CONTROL: the mode asked for is the mode reported.
        if OFF == 0xd0 { s.status = v }
    })
}
pub unsafe fn load64_acquire(a: usize) -> u64 { unsafe { (a as *const u64).read_volatile() } }
pub fn publish() { SIM.with_borrow_mut(|s| s.log.push("dsb".into())) }
#[path = "sim_kernel.rs"]
mod kernel;
pub use kernel::{sim_adopt, sim_domain, sim_kill};
pub fn ticks() -> u64 {
    static START: std::sync::OnceLock<std::time::Instant> = std::sync::OnceLock::new();
    START.get_or_init(std::time::Instant::now).elapsed().as_nanos() as u64
}
pub fn syscall(op: u64, a: u64, b: u64) -> u64 {
    if kernel::handles(op, a) { return kernel::syscall(op, a, b) }
    SIM.with_borrow_mut(|s| match op {
        5 => { s.mapped = true; s.log.push("acquire".into()); s.slot += 1; s.slot }
        4 => { s.mapped = false; s.log.push("release".into()); 0 }
        3 => s.script.remove(0),
        1 => 0,
        2 if s.pass_first > 0 => { s.pass_first -= 1; 1 }
        2 if s.fail_calls > 0 => { s.fail_calls -= 1; 0 }
        _ => { let _ = a; 1 }
    })
}
