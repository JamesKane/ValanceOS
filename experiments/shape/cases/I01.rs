#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// A gift is moved: it can't be used after it's sent.
struct P;
impl Protocol for P { const ID: u64 = 1; type Req = Frame; type Rep = Ack; type Gives = Raiser; type Gets = (); }
pub fn case(e: &Endpoint<P>, r: Raiser, f: Frame) {
    let _ = e.call(f, r);
    r.raise(); // @bad
}
