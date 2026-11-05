#![no_std]
#![forbid(unsafe_code)]
use model::*;
pub fn case(g: Grants) {
    let v = g.rcsu.fuses().read();
    g.rcsu.pgctrl().write(v); // @ok
    g.rcsu.fuses().write(v); // @bad
}
