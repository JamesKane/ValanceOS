#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// Keep a view in state that outlives the power cycle.
struct Persist<'a> { r: Option<Regs<'a, Dpu4>> }
pub fn case(g: Grants) {
    let mut p = Persist { r: None };
    for _ in 0..2 {
        let l = Lease::acquire(&g.dpu).unwrap();
        p.r = Some(l.window()); // @bad
        l.release();
    }
    let _ = &mut p;
}
