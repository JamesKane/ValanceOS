#![no_std]
#![forbid(unsafe_code)]
use model::*;
pub fn case(g: Grants) -> u32 {
    let gpu = g.gpu;
    gpu.id() // @bad
    gpu.domain_on().clocks_on().assert_reset().release_reset().enable_qchannel(&g.rcsu).id() // @ok
}
