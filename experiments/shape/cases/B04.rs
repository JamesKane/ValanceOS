#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use q8b::*;
// Q8B: the CDSP's graphs fail on memory that isn't cacheable.
pub fn case(g: Grants) {
    let l = Lease::acquire(&g.cdsp).unwrap();
    let s = l.stream().unwrap();
    let _ = s.lend(g.weights.clean()); // @bad
    let _ = s.lend(g.weights); // @ok
}
