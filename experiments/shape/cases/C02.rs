#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// Use a child's boot endpoint after giving it away.
pub fn case(g: Grants, m: &Memory<Full, NoCpu>) {
    let Ok((e, _s)) = g.own.endpoint::<Handover>() else { return };
    let _ = g.own.spawn(m, 1, e);
    let _ = e.call(Frame { width: 1, height: 1, stride: 4 }, todo!()); // @bad
}
