#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// Release the lease while a register view is alive.
pub fn case(g: Grants) {
    let l = Lease::acquire(&g.dpu).unwrap();
    let r = l.window();
    l.release(); // @bad
    r.gcu_control().write(1);
    l.release(); // @ok
}
