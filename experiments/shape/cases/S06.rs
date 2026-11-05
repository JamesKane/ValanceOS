#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// DPU3's stream in DPU4's table of frames.
pub fn case(g: Grants, t: &mut drv_dpu::Flight<Dpu4>) {
    let l3 = Lease::acquire(&g.other).unwrap(); // @bad
    let l4 = Lease::acquire(&g.dpu).unwrap(); // @ok
    let s = l3.stream().unwrap(); // @bad
    let s = l4.stream().unwrap(); // @ok
    let _ = t.show(&s, g.frame.clean());
}
