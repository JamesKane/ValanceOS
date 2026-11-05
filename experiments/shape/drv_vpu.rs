//! One VPU driver for Sky1 and K3. It names no chip: everything that differs
//! comes in through `I`.
#![no_std]
#![forbid(unsafe_code)]
use classes::*;
use qos::*;

/// A parameter is read, not tested for: no `if board == ...` anywhere.
pub fn decoders<I: LinlonInstance>() -> u32 { if I::AV1 { 12 } else { 11 } }

pub fn session<I: LinlonInstance>(lease: &Lease<I>, b: Buffer<Clean>) -> Result<Buffer<Stale>, Refused>
where Clean: Visible<I>,
{
    let regs = lease.window();
    let s = lease.stream()?;
    let mut loan = s.lend(b).map_err(|(_, e)| e)?;
    regs.lirqve0().write(0);
    loop {
        match lease.wait() {
            Event::Line => {
                match loan.try_retire(|l| regs.quiet::<I>(l)) {
                    Ok(done) => return Ok(done),
                    Err(still) => loan = still,
                }
            }
            Event::Call => {}
            // Quiesce with the device busy: no proof, so the Loan stays out,
            // and the memory comes back when the block is reset.
            Event::Quiesce => { let _ = loan; return Err(Refused::Revoked) }
        }
    }
}
