#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// A driver declares its own instance, at an address of its choosing.
struct Evil; // @bad
unsafe impl Instance for Evil { type Class = LinlonD6; type Base = Fixed<0x1500_0000>; const ID: u32 = 104; } // @bad
pub fn case() {}
