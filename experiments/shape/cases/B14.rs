#![no_std]
#![forbid(unsafe_code)]
use qos::*;
// A record read at each vblank is read, not written, and only by copy.
pub fn case(m: &ReadMap) -> Option<u64> {
    let _: &u64 = m.as_ref(); // @bad
    m.load64(0)
}
