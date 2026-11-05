#![no_std]
#![forbid(unsafe_code)]
use model::*;
pub fn case(mut g: Grants) -> u32 {
    let lease = g.dpu4.power();
    let regs = lease.regs();
    drop(lease); // @bad
    let v = regs.status();
    drop(lease); // @ok
    v
}
