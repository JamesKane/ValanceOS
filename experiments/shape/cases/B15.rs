#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// A CPU-cached pool to a Master that never snoops.
pub fn case(d: &Stream<Dpu4>, m: &Memory<Full, NoCpu>, c: &Memory<Full, Cached>) {
    let _ = d.attach(c); // @bad
    let _ = d.attach(m); // @ok
}
