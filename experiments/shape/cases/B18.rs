#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// Take a pool from a Master nothing can stop, on nobody's word.
pub fn case(a: Attached<G720>, d: Attached<Dpu4>, r: &Regs<'_, G720>) {
    a.detach(); // @bad
    let _ = a.try_detach(|x| r.flushed(x)); // @ok
    d.detach();
}
