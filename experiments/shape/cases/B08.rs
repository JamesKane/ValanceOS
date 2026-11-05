#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use q8b::*;
// Q8B: an address without the stream's bits hangs the SoC, with no SMMU fault.
pub fn case(loan: &Loan<Adsp>) -> AudioBlock {
    AudioBlock { addr: 0x8000_0000, len: 192, flags: 0 } // @bad
    AudioBlock { addr: loan.addr(), len: 192, flags: 0 } // @ok
}
