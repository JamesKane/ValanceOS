#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// A reader's capability used to let a Master write.
pub fn case(g: &Stream<G720>, m: &Memory<Full, NoCpu>) {
    let r = m.attenuate().unwrap();
    let _ = g.attach_rw(&r); // @bad
    let _ = g.attach(&r); // @ok
}
