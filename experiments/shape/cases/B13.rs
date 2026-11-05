#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use q8b::*;
// A proof about one frame, used to take back another the display still reads.
pub fn case(l: &Lease<Display>, shown: Loan<Display>, old: Loan<Display>) {
    let r = l.window();
    let _ = shown.try_retire(|_| r.flipped(&old)); // @bad
    let _ = shown.try_retire(|x| r.flipped(x)); // @ok
}
