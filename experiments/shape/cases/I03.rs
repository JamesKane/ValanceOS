#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// A session's memory is for CPUs: no Master can be attached to it.
pub fn case(s: &Stream<Dpu4>, shared: &Memory<Full, Shared>, pool: &Memory<Full, NoCpu>) {
    let _ = s.attach(shared); // @bad
    let _ = s.attach(pool); // @ok
}
