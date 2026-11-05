#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use q8b::*;
// Q8B: take a scan-out buffer back from a display in bypass, on nobody's word.
pub fn case(g: Grants) {
    let l = Lease::acquire(&g.display).unwrap();
    let r = l.window();
    let s = l.stream().unwrap();
    let Ok(loan) = s.lend(g.frame.clean()) else { return };
    let _ = loan.retire(); // @bad
    let _ = loan.try_retire(|l| r.flipped(l)); // @ok
}
