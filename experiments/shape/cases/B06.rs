#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use q8b::*;
// Q8B: writing CBAR with type 0, even the 0 it held, resets the SoC.
pub fn case(l: &Lease<GpuSmmu>) {
    let r = l.window();
    r.cbar().write(0); // @bad
    r.cbar().write(Cbar::STAGE1_BYPASS); // @ok
}
