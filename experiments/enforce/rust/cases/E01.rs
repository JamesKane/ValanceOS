#![no_std]
#![forbid(unsafe_code)]
use model::*;
pub fn case(g: Grants) {
    let _ = g;
    let _r: Gpu<Off> = Gpu { _s: core::marker::PhantomData }; // @bad
}
