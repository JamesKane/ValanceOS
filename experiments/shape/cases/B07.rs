#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use q8b::*;
// Q8B: an SMR pair the hypervisor doesn't recognise resets the SoC.
pub fn case(l: &Lease<GpuSmmu>) {
    let r = l.window();
    r.smr().write(Smr(0x0c01_0000)); // @bad
    r.smr().write(Smr::GPU0); // @ok
}
