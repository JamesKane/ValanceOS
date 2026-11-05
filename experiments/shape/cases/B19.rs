#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// A proof about one attachment, used for another.
pub fn case(a: Attached<G720>, b: Attached<G720>, r: &Regs<'_, G720>) {
    let _ = a.try_detach(|_| r.flushed(&b)); // @bad
    let _ = a.try_detach(|x| r.flushed(x)); // @ok
}
