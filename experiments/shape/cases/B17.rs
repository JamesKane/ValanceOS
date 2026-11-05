#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// Write through a read-only capability, or a pool with no CPU mapping.
pub fn case(m: &Memory<Full, Uncached>, n: &Memory<Full, NoCpu>) {
    let r = m.attenuate().unwrap();
    let _ = r.write_map(); // @bad
    let _ = n.write_map(); // @bad
    let _ = m.write_map(); // @ok
}
