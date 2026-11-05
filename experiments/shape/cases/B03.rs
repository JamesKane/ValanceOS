#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use q8b::*;
// Q8B: share memory live with a Master that doesn't snoop.
pub fn case(g: Grants) {
    let l = Lease::acquire(&g.display).unwrap(); // @bad
    let l = Lease::acquire(&g.cdsp).unwrap(); // @ok
    let s = l.stream().unwrap();
    let _ = s.share(g.weights);
}
