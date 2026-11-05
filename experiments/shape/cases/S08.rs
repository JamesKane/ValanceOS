#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// Read a buffer a device may have written, without invalidating.
pub fn case(g: Grants) -> Option<u32> {
    let l = Lease::acquire(&g.dpu).unwrap();
    let s = l.stream().unwrap();
    let Ok(loan) = s.lend(g.frame.clean()) else { return None };
    let b = loan.retire();
    b.peek(0) // @bad
    b.invalidate().peek(0) // @ok
}
