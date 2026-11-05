#![no_std]
#![forbid(unsafe_code)]
use model::*;
pub fn case(mut g: Grants) {
    let lease = g.dpu4.power();
    let mut b = g.buf.clean();
    b.fill(1);
    let loan = lease.scanout(b);
    b.fill(2); // @bad
    let mut b = loan.retire();
    b.fill(3);
    core::mem::forget(b);
}
