#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// Kill twice: the right is spent.
pub fn case(c: Child) {
    c.kill();
    c.kill(); // @bad
}
