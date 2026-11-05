#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// Ring a doorbell twice on one publication: the device reads stale descriptors.
pub fn case(mut g: Grants) {
    let l = Lease::acquire(&g.dpu).unwrap();
    let r = l.window();
    let Ok(p) = g.ring.push(Desc { addr: 0, len: 0, flags: 0 }) else { return };
    r.gcu_config_valid0().ring(p, 1);
    r.gcu_config_valid0().ring(p, 1); // @bad
}
