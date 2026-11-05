#![no_std]
#![forbid(unsafe_code)]
use model::*;
pub fn case(g: Grants) {
    g.mbox.set_watermark::<32>(); // @ok
    g.mbox.set_watermark::<33>(); // @bad
}
