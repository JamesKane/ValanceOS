#![no_std]
#![forbid(unsafe_code)]
use model::*;
pub fn case(mut g: Grants) {
    g.dpu4.bind(g.stream4); // @ok
    g.dpu4.bind(g.stream3); // @bad
}
