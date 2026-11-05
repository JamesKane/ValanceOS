#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// The right to kill a child doesn't travel in a reply either.
struct G;
impl Protocol for G { const ID: u64 = 1; type Req = Frame; type Rep = Ack; type Gives = (); type Gets = Child; } // @bad
impl Protocol for G { const ID: u64 = 1; type Req = Frame; type Rep = Ack; type Gives = (); type Gets = (); } // @ok
pub fn case(_: Endpoint<G>) {}
