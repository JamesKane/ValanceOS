#![no_std]
#![forbid(unsafe_code)]
use qos::*;
// A message with padding: four bytes of the sender's stack cross the boundary.
wire!(struct Leaky { n: u32, a: u64 }); // @bad
wire!(struct Tight { a: u64, n: u32, m: u32 }); // @ok
