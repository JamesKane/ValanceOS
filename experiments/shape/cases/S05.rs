#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// Use a stream after sending it to another domain.
pub fn case(g: Grants) {
    let l = Lease::acquire(&g.dpu).unwrap();
    let s = l.stream().unwrap();
    let f = Frame { width: 1, height: 1, stride: 4 };
    let _ = g.compositor.call(f, s);
    let _ = s.lend(g.frame.clean()); // @bad
}
