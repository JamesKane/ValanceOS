//! A display driver as it would really be written. No `unsafe`, and generic
//! over which DPU it drives, so the same source serves all five.
//!
//! The shape is the point: **a lease is a stack frame.** `Lease` lives in
//! `main`, views live in `session`, and a quiesce is what makes `session`
//! return. What must outlive a power cycle is in `Persist`, which can't hold
//! a view, because a view borrows the lease.
#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;

/// Survives power cycles: no views, no streams.
pub struct Persist { pub flips: u32, pub cycles: u32 }

pub fn session<I>(lease: &Lease<I>, ring: &mut Ring<Desc>, p: &mut Persist) -> Result<(), Refused>
where I: Instance<Class = LinlonD6>,
{
    let regs = lease.window();
    let dpu = match Dpu::inherit(&regs).look() {
        Seen::Scanning(d) => d,        // firmware left it lit
        Seen::Stopped(d) => d.start(),
    };
    loop {
        match lease.wait() {
            Event::Line => {
                regs.gcu_irq_clear().write(1);
                // A full ring is a frame not shown, not an error to die of.
                if let Ok(done) = ring.push(Desc { addr: 0, len: 0, flags: p.flips }) {
                    dpu.flip(done);
                    p.flips += 1;
                }
            }
            Event::Call => {}
            Event::Quiesce => {
                dpu.stop();
                return Ok(());
            }
        }
    }
}

pub fn serve<I>(port: &SupplyPort<I>, ring: &mut Ring<Desc>, p: &mut Persist, cycles: u32) -> Result<(), Refused>
where I: Instance<Class = LinlonD6>,
{
    for _ in 0..cycles {
        let lease = Lease::acquire(port)?;
        session(&lease, ring, p)?;
        lease.release();
        p.cycles += 1;
    }
    Ok(())
}

/// Scan-out with a Loan table, as a real driver keeps in-flight frames.
pub struct Flight<I> { pub slots: [Option<Loan<I>>; 3], pub next: usize }
impl<I: Instance<Class = LinlonD6> + Confined> Flight<I> where Clean: Visible<I> {
    /// Lends a frame, and takes back the one three frames ago.
    pub fn show(&mut self, s: &Stream<I>, b: Buffer<Clean>) -> Result<Option<Buffer<Stale>>, Refused> {
        let loan = s.lend(b).map_err(|(_, e)| e)?;
        let old = self.slots[self.next].replace(loan).map(Loan::retire);
        self.next = (self.next + 1) % 3;
        Ok(old)
    }
}

/// The same class of code for something found at run time.
pub fn disk_version(g: &Grants) -> u32 { g.disk.open(|r| r.version().read()) }

/// What cost/ measures: one flip's worth of register traffic.
#[inline(never)]
pub fn hot_path(lease: &Lease<Dpu4>) -> u32 {
    let r = lease.window();
    r.gcu_irq_clear().write(1);
    r.gcu_control().write(3);
    r.gcu_status().read().value()
}

/// One frame pool, reached by the display and the GPU at once, and made once
/// per Stream. No frame-path call appears here.
pub fn pool(d: &Lease<Dpu4>, g: &Lease<G720>, m: &Memory<Full, NoCpu>) -> Result<(), Refused> {
    let (ds, gs) = (d.stream()?, g.stream()?);
    let scanning = ds.attach(&m.attenuate()?)?;
    let rendering = gs.attach_rw(m)?;
    let regs = g.window();
    scanning.detach();
    rendering.try_detach(|a| regs.flushed(a)).map_err(|_| Refused::Busy)
}

/// Reaches `load64`, so that both ISAs assemble it.
#[inline(never)]
pub fn read_stamp(m: &ReadMap) -> Option<u64> { m.load64(0) }
