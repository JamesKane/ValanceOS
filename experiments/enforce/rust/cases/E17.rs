#![no_std]
#![forbid(unsafe_code)]
use model::*;
pub fn case(_g: Grants) {
    discover(0x1000, |a, qa| {
        discover(0x2000, |b, qb| {
            a.ring(&qa);
            b.ring(&qb);
            a.ring(&qb); // @bad
        })
    })
}
