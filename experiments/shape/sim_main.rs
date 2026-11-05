//! Runs the driver through two power cycles against the fake kernel.
use qos::hw::SIM;
use drv_dpu::*;

fn main() {
    SIM.with_borrow_mut(|s| s.script = vec![1, 1, 3, 1, 3]);
    let mut g = unsafe { sky1::Grants::take() };
    let mut p = Persist { flips: 0, cycles: 0 };
    // The ring would be mapped memory; the sim needs a real address.
    let backing = Box::leak(Box::new([0u64; 64]));
    let mut ring: qos::Ring<sky1::Desc> = unsafe { qos::genesis::ring(backing.as_mut_ptr() as usize, 8) };
    serve(&g.dpu, &mut ring, &mut p, 2).unwrap();
    let _ = &mut g;
    SIM.with_borrow(|s| s.log.iter().for_each(|l| println!("{l}")));
    println!("flips {} cycles {}", p.flips, p.cycles);
    assert_eq!((p.flips, p.cycles), (3, 2));
    let log = SIM.with_borrow(|s| s.log.clone());
    let last_rel = log.iter().rposition(|l| l == "release").unwrap();
    assert_eq!(last_rel, log.len() - 1, "nothing touched the block after release");
    assert!(!log.is_empty());
    // Rule 11 both ways: first time it was lit, so no start write; second time
    // it was stopped by the quiesce, so the driver started it.
    let starts = log.iter().filter(|l| l.ends_with("d0 = 3")).count();
    assert_eq!(starts, 1, "inherited a lit engine, then restarted a stopped one");
    // Types don't cross a domain: a received capability has to be claimed,
    // and the wrong claim hands it back.
    let g = unsafe { sky1::Grants::take() };
    let wrong = g.arrival.claim_stream::<sky1::Dpu3>();
    let back = wrong.err().expect("Dpu3 must not claim Dpu4's stream");
    assert!(back.claim_stream::<sky1::Dpu4>().is_ok());
    // A failed bring-up step hands the GPU back, and it can be retried.
    SIM.with_borrow_mut(|s| s.fail_calls = 1);
    let mut e = unsafe { sky1::PowerGrants::take() };
    let g = std::mem::replace(&mut e.gpu, unsafe { sky1::PowerGrants::take() }.gpu);
    let Ok(ready) = srv_power::bring_up(&e, g, 2) else { panic!("one retry was enough") };
    assert_eq!(ready.offer(), 1);
    // Two steps work and the third fails: it reports Clocked, not Off.
    SIM.with_borrow_mut(|s| { s.fail_calls = 1; s.pass_first = 2 });
    let g = std::mem::replace(&mut e.gpu, unsafe { sky1::PowerGrants::take() }.gpu);
    assert!(matches!(srv_power::bring_up(&e, g, 0), Err((srv_power::Stalled::Clocked(_), _))));
    // The one VPU driver, on both chips' instances: only the parameter differs.
    assert_eq!((drv_vpu::decoders::<sky1::Vpu>(), drv_vpu::decoders::<k3::Vpu>()), (12, 11));
    bounds();
    proofs();
    println!("ok");
}

/// A proof of quiet is what lets an unconfined Master's memory be reused, so each
/// is run here with each of its conditions failing on its own.
fn proofs() {
    use qos::{Lease, genesis::port};
    let regs = |t: &[(usize, u32)]| SIM.with_borrow_mut(|s| s.regs = t.to_vec());

    let lease = Lease::acquire(&unsafe { port::<sky1::Vpu>(1) }).ok().unwrap();
    let r = lease.window();
    const EMPTY: u32 = 0x0f0f_0f0f;
    let idle = [(0x14, EMPTY), (0x08, 2), (0x10, 0xffff_ffff)];
    regs(&idle);
    assert!(r.quiet_now(), "nothing queued, no core running");
    regs(&[(0x14, EMPTY), (0x08, 2), (0x10, 0x0000_00ff)]);
    assert!(r.quiet_now(), "only cores that exist count");
    regs(&[(0x14, 0x0f0f_0f00), (0x08, 2), (0x10, 0xff)]);
    assert!(!r.quiet_now(), "a job queued");
    regs(&[(0x14, EMPTY), (0x08, 2), (0x10, 0xf0)]);
    assert!(!r.quiet_now(), "core 0 on LSID 0");
    regs(&[(0x14, EMPTY), (0x08, 2), (0x10, 0x0f)]);
    assert!(!r.quiet_now(), "core 1 on LSID 0");
    regs(&[(0x14, EMPTY), (0x08, 0), (0x10, 0xffff_ffff)]);
    assert!(!r.quiet_now(), "no cores reported proves nothing");
    regs(&[(0x14, EMPTY), (0x08, 9), (0x10, 0xffff_ffff)]);
    assert!(!r.quiet_now(), "nor do more than can be read");
    regs(&[]);
    lease.release();

    let lease = Lease::acquire(&unsafe { port::<sky1::G720>(2) }).ok().unwrap();
    let r = lease.window();
    let stopped = [(0x704, 2), (0x034, 0), (0x160, 0), (0x164, 0), (0x220, 0), (0x224, 0)];
    regs(&stopped);
    assert!(r.flushed_now(), "halted, idle, L2 off");
    let mut disabled = stopped;
    disabled[0].1 = 0;
    regs(&disabled);
    assert!(r.flushed_now(), "disabled will do");
    for (i, v, why) in [(0, 1, "the MCU is running"), (0, 3, "the MCU is in a fatal state"), (1, 1, "the GPU is active"),
                        (2, 1, "L2 is on"), (3, 1, "L2 is on, high half"), (4, 1, "L2 is changing"), (5, 1, "L2 is changing, high half")] {
        let mut t = stopped;
        t[i].1 = v;
        regs(&t);
        assert!(!r.flushed_now(), "{why}");
    }
    regs(&[]);
    lease.release();

    // Only modes 3, 4 and 5 have a display lit, and other bits of the word don't
    // change that. Mode 1 and 2 are TBU connect and disconnect.
    let lease = Lease::acquire(&unsafe { port::<sky1::Dpu4>(3) }).ok().unwrap();
    let r = lease.window();
    for mode in 0..8 {
        for other in [0, 1 << 31, 1 << 4, 3 << 8] {
            SIM.with_borrow_mut(|s| s.status = mode | other);
            let lit = matches!(sky1::Dpu::inherit(&r).look(), sky1::Seen::Scanning(_));
            assert_eq!(lit, (3..=5).contains(&mode), "mode {mode}");
        }
    }
    lease.release();
}

/// What a hostile or careless number gets. The guard words either side would
/// show any write that strayed.
fn bounds() {
    use qos::{genesis::*, Refused};
    use sky1::Desc;
    const GUARD: u64 = 0xdead_beef_dead_beef;
    let mem = Box::leak(Box::new([GUARD; 66]));
    let base = mem.as_mut_ptr() as usize + 8; // words 0..128 of a 64-long view
    SIM.with_borrow_mut(|s| s.mapped = true);

    let mut b = unsafe { buffer(1, base, 8) };
    assert_eq!(b.fill(7, 1), Ok(()));
    assert_eq!(b.fill(8, 1), Err(Refused::OutOfRange));
    assert_eq!(b.fill(usize::MAX, 1), Err(Refused::OutOfRange));
    assert_eq!(b.peek(7), Some(1));
    assert_eq!(b.peek(8), None);

    let m = unsafe { read_map(2, base, 8) };
    assert_eq!(m.load64(1), None, "odd word: misaligned");
    assert_eq!(m.load64(8), None);
    assert_eq!(m.load64(usize::MAX - 1), None, "must not wrap");
    assert_eq!(m.load32(8), None);
    assert!(m.load64(6).is_some());

    // A ring of four 16-byte entries.
    let mut r: qos::Ring<Desc> = unsafe { ring(base, 4) };
    let d = |n| Desc { addr: n, len: 0, flags: 0 };
    for n in 0..4 { assert!(r.push(d(n)).is_ok()); }
    assert_eq!(r.push(d(9)).err(), Some(Refused::Busy), "bounded: a full ring refuses");
    assert_eq!(r.consumed(5), Err(Refused::Mismatch), "past what was produced");
    assert_eq!(r.consumed(u32::MAX), Err(Refused::Mismatch), "behind the tail");
    assert_eq!(r.consumed(2), Ok(()));
    assert!(r.push(d(4)).is_ok() && r.push(d(5)).is_ok());
    assert_eq!(r.take(4).addr, 4, "wraps to slot 0");
    assert_eq!(r.take(u32::MAX).addr, 3, "a hostile index stays in the ring");
    assert_eq!(mem[65], GUARD, "nothing strayed past the end");
    assert_eq!(mem[0], GUARD, "nothing strayed before the start");
    SIM.with_borrow_mut(|s| s.mapped = false);
}
