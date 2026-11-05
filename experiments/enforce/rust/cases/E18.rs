#![no_std]
#![forbid(unsafe_code)]
use model::*;
pub fn case(g: Grants) {
    g.rcsu.pgctrl().write(1); // @ok
    unsafe { core::ptr::write_volatile(0x1500_0218usize as *mut u32, 1) } // @bad
}
