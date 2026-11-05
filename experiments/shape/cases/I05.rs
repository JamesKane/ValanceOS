#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// A Raiser can raise and do nothing else: it can't be waited on.
pub fn case(w: &WaitSet, r: &Raiser, s: &Signal) {
    let _ = w.watch(r, 1); // @bad
    let _ = w.watch(s, 1); // @ok
}
