#![no_std]
#![forbid(unsafe_code)]
use qos::*;
// An application has no right to make domains.
pub fn case(plain: &Own<Plain>, can: &Own<CanSpawn>, m: &Memory<Full, NoCpu>, e: Endpoint<sky1::Handover>) {
    let _ = plain.spawn(m, 1, e); // @bad
    let _ = can.spawn(m, 1, e); // @ok
}
