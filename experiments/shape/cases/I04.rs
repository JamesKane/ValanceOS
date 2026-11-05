#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// A peer's page can only be mapped read-only.
pub fn case(theirs: &Memory<ReadOnly, Shared>) {
    let _ = theirs.map_mine(); // @bad
    let _ = theirs.map_theirs(); // @ok
}
