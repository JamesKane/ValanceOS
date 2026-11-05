#![no_std]
#![forbid(unsafe_code)]
use model::*;
fn give(_g: Gpu<Off>) {}
pub fn case(g: Grants) {
    let gpu = g.gpu;
    let _on = gpu.domain_on();
    give(gpu); // @bad
}
