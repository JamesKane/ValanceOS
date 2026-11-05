#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// Use a view from another thread of the domain.
pub fn case(g: Grants) {
    let l = Lease::acquire(&g.dpu).unwrap();
    let r = l.window();
    scoped(|| r.gcu_control().write(1)); // @bad
    r.gcu_control().write(1); // @ok
    scoped(|| {}); // @ok
}
