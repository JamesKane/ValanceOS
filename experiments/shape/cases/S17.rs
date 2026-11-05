#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// Use a failed step's GPU as though the step had worked.
pub fn case(e: PowerGrants) -> u32 {
    match e.gpu.domain_on(&e.smc) {
        Ok(g) => { let _ = g; 1 }
        Err(s) => { let _ = s.at.clocks_on(&e.mbox); 0 } // @bad
        Err(s) => { let _ = s.at.domain_on(&e.smc); 0 } // @ok
    }
}
