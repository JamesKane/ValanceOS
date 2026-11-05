#![no_std]
#![forbid(unsafe_code)]
use model::*;
const fn w(base: u64, size: u64) -> Win { Win { base, size } }
const M: &[Win] = &[
    w(0x1401_0000, 0x2_0000), // DPU0
    w(0x1408_0000, 0x2_0000), // DPU1
    w(0x1409_0000, 0x2_0000), // @bad
];
const _: () = check_machine(M);
pub fn case(_g: Grants) {}
