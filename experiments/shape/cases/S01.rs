#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// The probe allowed this: a write after the clean undoes it.
pub fn case(g: Grants) {
    let mut b = g.frame;
    b.fill(0, 1); // @ok
    let mut b = b.clean();
    b.fill(0, 1); // @bad
    let _ = b;
}
