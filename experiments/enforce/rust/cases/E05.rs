#![no_std]
#![forbid(unsafe_code)]
use model::*;
pub fn case(g: Grants) -> u32 {
    let gpu = g.gpu.domain_on();
    let gpu = gpu.clocks_on(); // @ok
    let gpu = gpu.assert_reset();
    gpu.release_reset().enable_qchannel(&g.rcsu).id()
}
