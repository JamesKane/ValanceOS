#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// A capability as plain data in a message.
wire!(struct Bad { n: u32, m: u32, s: Stream<Dpu4> }); // @bad
wire!(struct Fine { n: u32, m: u32, a: u64 }); // @ok
