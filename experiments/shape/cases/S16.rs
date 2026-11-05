#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// Skip a bring-up step. A provider can't either.
pub fn case(e: PowerGrants) {
    let Ok(g) = e.gpu.domain_on(&e.smc) else { return };
    let Ok(g) = g.clocks_on(&e.mbox) else { return }; // @ok
    let Ok(g) = g.run_on(&e.acpi) else { return };
    let _ = g.release_reset().qchannels_on().offer();
}
