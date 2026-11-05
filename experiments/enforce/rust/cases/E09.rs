#![no_std]
#![forbid(unsafe_code)]
use model::*;
pub fn case(mut g: Grants) {
    let lease = g.dpu4.power();
    let loan = lease.scanout(g.buf); // @bad
    let loan = lease.scanout(g.buf.clean()); // @ok
    let _ = loan.retire();
}
