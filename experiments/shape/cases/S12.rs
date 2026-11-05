#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// Make a register view with no lease.
pub fn case() {
    let m = Mint { base: Fixed::<0x1500_0400>::THIS, _l: core::marker::PhantomData }; // @bad
    let r: Reg<'_, _, 0, Rw> = Reg::of(&m); // @bad
    r.write(1); // @bad
}
