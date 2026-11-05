//! The supply server's half of the GPU. Incident 1 was a register read before
//! five steps. Here the five steps belong to the provider, and the driver
//! only ever sees a lease, so it holds no RCSU window and has no order to get
//! wrong. Each step goes through a different owner, and each can fail.
#![no_std]
#![forbid(unsafe_code)]
use qos::Refused;
use sky1::*;

/// Where a bring-up stopped: the true state, so the caller can back out of
/// it. Reporting `Off` here after the domain came on would be a lie the types
/// can't catch, which is why no one can make a `Gpu<Off>` to report.
pub enum Stalled { Off(Gpu<Off>), DomainOn(Gpu<DomainOn>), Clocked(Gpu<Clocked>) }

pub fn bring_up(e: &PowerGrants, g: Gpu<Off>, retries: u32) -> Result<Gpu<Ready>, (Stalled, Refused)> {
    let mut off = g;
    let mut left = retries;
    let on = loop {
        match off.domain_on(&e.smc) {
            Ok(g) => break g,
            Err(Stuck { at, why }) if left == 0 => return Err((Stalled::Off(at), why)),
            Err(Stuck { at, .. }) => { off = at; left -= 1 }
        }
    };
    let clocked = on.clocks_on(&e.mbox).map_err(|s| (Stalled::DomainOn(s.at), s.why))?;
    let repaired = clocked.run_on(&e.acpi).map_err(|s| (Stalled::Clocked(s.at), s.why))?;
    Ok(repaired.release_reset().qchannels_on())
}
