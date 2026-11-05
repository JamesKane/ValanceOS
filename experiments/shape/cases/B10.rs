#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use q8b::*;
// Pass a rendered buffer to a Master that can't read memory the CPU never cleaned.
pub fn case(loan: Loan<Gpu>, d: &Stream<Display>, c: &Stream<Cdsp>) {
    let _ = loan.pass(c); // @bad
    let _ = loan.pass(d); // @ok
}
