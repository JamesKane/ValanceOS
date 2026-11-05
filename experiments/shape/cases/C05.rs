#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// Two ends of one Endpoint can't disagree on the protocol.
pub fn case(o: &Own<CanSpawn>) -> Option<(Endpoint<Handover>, Server<ScmiSmc>)> {
    o.endpoint().ok() // @bad
    None // @ok
}
