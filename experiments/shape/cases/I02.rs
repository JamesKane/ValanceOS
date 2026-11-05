#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// A call is answered once.
struct Q;
impl Protocol for Q { const ID: u64 = 1; type Req = Frame; type Rep = Ack; type Gives = (); type Gets = (); }
pub fn case(i: Incoming<Q>, a: Ack) {
    let _ = i.reply.send(a, ());
    let _ = i.reply.send(a, ()); // @bad
}
