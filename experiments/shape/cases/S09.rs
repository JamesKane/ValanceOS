#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// A cached buffer to a Master that never snoops.
pub fn case(g: Grants) {
    let l = Lease::acquire(&g.dpu).unwrap();
    let s = l.stream().unwrap();
    let _ = s.lend(g.frame); // @bad
    let _ = s.lend(g.frame.clean()); // @ok
}
