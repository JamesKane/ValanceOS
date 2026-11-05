#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// Only the raising half of a Signal moves. The waiting half stays.
struct G;
impl Protocol for G { const ID: u64 = 1; type Req = Frame; type Rep = Ack; type Gives = (); type Gets = Signal; } // @bad
impl Protocol for G { const ID: u64 = 1; type Req = Frame; type Rep = Ack; type Gives = (); type Gets = Raiser; } // @ok
pub fn case(_: Endpoint<G>) {}
