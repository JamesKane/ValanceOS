#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// Rule 11: act on an inherited block before looking at it.
pub fn case(mut g: Grants) {
    let l = Lease::acquire(&g.dpu).unwrap();
    let r = l.window();
    let d = Dpu::inherit(&r);
    let Ok(p) = g.ring.push(Desc { addr: 0, len: 0, flags: 0 }) else { return };
    d.flip(p); // @bad
    if let Seen::Scanning(d) = d.look() { d.flip(p); } // @ok
}
