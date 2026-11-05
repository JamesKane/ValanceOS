#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use q8b::*;
// Q8B: one DSP's address in a message for the other.
pub fn case(a: &Loan<Adsp>, c: &Loan<Cdsp>) -> AudioBlock {
    AudioBlock { addr: c.addr(), len: 192, flags: 0 } // @bad
    AudioBlock { addr: a.addr(), len: 192, flags: 0 } // @ok
}
