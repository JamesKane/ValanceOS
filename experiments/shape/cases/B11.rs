#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use q8b::*;
// Pass a buffer on from a Master nothing can stop.
pub fn case(from: Loan<Display>, ok: Loan<Gpu>, g: &Stream<Display>, h: &Stream<Gpu>) {
    let _ = from.pass(h); // @bad
    let _ = ok.pass(g); // @ok
}
