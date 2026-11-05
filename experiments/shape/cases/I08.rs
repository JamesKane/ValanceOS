#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// A Link carries data, never an address.
pub fn case(m: Mine, t: Theirs) {
    let _ = Link::<&'static u32, Ack>::open(m, t, 8, 8); // @bad
    let _ = Link::<Frame, Ack>::open(m, t, 8, 8); // @ok
}
