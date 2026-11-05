#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// A discovered device's view escapes its brand.
pub fn case(g: Grants) {
    let r = g.disk.open(|r| r); // @bad
    let v = r.version().read(); // @bad
    let v = g.disk.open(|r| r.version().read()); // @ok
    let _ = v;
}
