#![no_std]
#![forbid(unsafe_code)]
use model::*;
pub fn case(mut g: Grants) {
    let s = g.stream4;
    g.dpu4.bind(s);
    g.dpu4.bind(s); // @bad
}
