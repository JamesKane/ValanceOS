#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// Send the right to kill to another domain.
struct Pass;
impl Protocol for Pass { const ID: u64 = 1; type Req = Frame; type Rep = Ack; type Gives = Child; type Gets = (); } // @bad
impl Protocol for Pass { const ID: u64 = 1; type Req = Frame; type Rep = Ack; type Gives = Raiser; type Gets = (); } // @ok
pub fn case() {}
