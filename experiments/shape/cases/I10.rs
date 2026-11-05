#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// The kernel writes a Ready. Nothing else can make one claim a reason.
pub fn case() -> qos::Ready {
    qos::Ready { key: 1, why: 4 } // @bad
    qos::Ready::NONE // @ok
}
