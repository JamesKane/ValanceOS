#![no_std]
#![forbid(unsafe_code)]
use model::*;
pub fn case(g: Grants) {
    let c = Counter::new();
    run_on(g.core1, || c.bump()); // @bad
    run_on(g.core1, move || c.bump()); // @ok
    c.bump(); // @bad
}
