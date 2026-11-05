//! `vcore::wait`: timers against a plain model, then the loop on the fake kernel.
use qos::{*, hw::{sim_adopt as hw_adopt, sim_domain, sim_kill}};
use std::{alloc::{GlobalAlloc, Layout, System}, cell::Cell, sync::{Mutex, atomic::{AtomicBool, AtomicU64, AtomicUsize, Ordering}}, thread, time::Duration};
use vcore::wait::{self, *};
use vcore::wait::Event as E;

std::thread_local! { static ALLOCATED: Cell<usize> = const { Cell::new(0) }; }
struct Counting;
unsafe impl GlobalAlloc for Counting {
    unsafe fn alloc(&self, l: Layout) -> *mut u8 { ALLOCATED.set(ALLOCATED.get() + 1); unsafe { System.alloc(l) } }
    unsafe fn dealloc(&self, p: *mut u8, l: Layout) { unsafe { System.dealloc(p, l) } }
}
#[global_allocator]
static COUNTING: Counting = Counting;

fn rng() -> impl FnMut(u64) -> u64 {
    let mut x = 0x9e37_79b9_7f4a_7c15u64;
    move |n| { x ^= x << 13; x ^= x >> 7; x ^= x << 17; x % n }
}

#[test]
fn timers_agree_with_a_plain_list_and_never_allocate() {
    let mut rnd = rng();
    let mut t = Timers::new(32).unwrap();
    // (at, order set, key, handle)
    let mut model: Vec<(u64, u64, u64, Timer)> = Vec::with_capacity(64);
    let (mut now, mut order, mut fired, mut cancelled) = (0u64, 0u64, 0, 0);
    let before = ALLOCATED.get();
    for _ in 0..300_000 {
        match rnd(4) {
            0 | 1 => {
                let (at, key) = (now + rnd(50), rnd(1000));
                match t.set(Instant(at), rnd(10), key) {
                    Ok(h) => { model.push((at, order, key, h)); order += 1 }
                    Err(e) => { assert_eq!(e, Refused::Busy); assert_eq!(model.len(), 32) }
                }
            }
            2 if !model.is_empty() => {
                let (.., h) = model.swap_remove(rnd(model.len() as u64) as usize);
                assert!(t.cancel(h));
                assert!(!t.cancel(h), "cancelled once");
                cancelled += 1;
            }
            _ => {
                now += rnd(20);
                assert_eq!(t.due(Instant(now)), model.iter().filter(|m| m.0 <= now).count());
                while let Some(key) = t.take(Instant(now)) {
                    let i = (0..model.len()).min_by_key(|&i| (model[i].0, model[i].1)).unwrap();
                    assert!(model[i].0 <= now, "never early");
                    assert_eq!(model[i].2, key, "soonest first, then in order set");
                    let (.., h) = model.swap_remove(i);
                    assert!(!t.cancel(h), "a fired timer can't be cancelled");
                    fired += 1;
                }
                assert!(model.iter().all(|m| m.0 > now), "nothing due is left");
            }
        }
        assert_eq!(t.len(), model.len());
    }
    assert_eq!(ALLOCATED.get(), before, "C.12's list, CDS 19.3's rule");
    assert!(fired > 10_000 && cancelled > 10_000, "{fired} {cancelled}");
}

#[test]
fn leeway_lets_timers_share_a_wake() {
    let mut t = Timers::new(4).unwrap();
    t.set(Instant(100), 50, 1).unwrap();
    t.set(Instant(120), 5, 2).unwrap();
    assert_eq!(t.wake_by(), Some(Instant(125)), "awake for the stricter, later one");
    assert_eq!(t.due(Instant(125)), 2, "and both go then");
    t.set(Instant(u64::MAX - 1), u64::MAX, 3).unwrap();
    assert_eq!(t.wake_by(), Some(Instant(125)), "leeway saturates");
}

// ---- On the fake kernel -----------------------------------------------------

static KERNEL: Mutex<()> = Mutex::new(());
static DOMAINS: AtomicU64 = AtomicU64::new(1000);
const SECOND: u64 = 1_000_000_000;
wire!(struct N { v: u32 });
struct P;
impl Protocol for P { const ID: u64 = 0x77; type Req = N; type Rep = N; type Gives = (); type Gets = (); }

fn own() -> Own<Plain> { unsafe { genesis::own(0) } }
fn clock() -> Clock { unsafe { genesis::clock(1 << 32) } }
fn domain() -> u64 { let d = DOMAINS.fetch_add(1, Ordering::Relaxed); sim_domain(d); d }
fn make(timers: usize) -> (std::sync::MutexGuard<'static, ()>, Own<Plain>, Loop) {
    let g = KERNEL.lock().unwrap_or_else(|e| e.into_inner());
    domain();
    let o = own();
    let lp = Loop::new(&o, clock(), 4, timers).unwrap();
    (g, o, lp)
}
fn soon(lp: &Loop) -> Mode { Mode::WaitUntil(lp.now().after(10 * SECOND)) }

#[test]
fn poll_returns_and_a_deadline_is_kept() {
    let (_g, _o, mut lp) = make(0);
    assert_eq!(lp.next(Mode::Poll, &mut []), None);
    let at = lp.now().after(30_000_000);
    assert_eq!(lp.next(Mode::WaitUntil(at), &mut []), None);
    assert!(lp.now() >= at, "not early");
    assert_eq!(lp.next(Mode::WaitUntil(Instant(0)), &mut []), None, "a past deadline doesn't sleep");
}

#[test]
fn a_timer_fires_at_its_moment_and_not_before() {
    let (_g, _o, mut lp) = make(4);
    let at = lp.now().after(30_000_000);
    lp.timers().set(at, 0, 7).unwrap();
    let early = lp.now().after(1_000_000);
    let gone = lp.timers().set(early, 0, 8).unwrap();
    assert!(lp.timers().cancel(gone));
    assert_eq!(lp.next(Mode::Wait, &mut []), Some(E::Timer { key: 7 }));
    assert!(lp.now() >= at);
    assert_eq!(lp.next(Mode::Poll, &mut []), None);
}

#[test]
fn a_deadline_before_a_timer_returns_and_the_timer_survives() {
    let (_g, _o, mut lp) = make(4);
    let later = lp.now().after(60_000_000);
    lp.timers().set(later, 0, 1).unwrap();
    let first = lp.now().after(5_000_000);
    assert_eq!(lp.next(Mode::WaitUntil(first), &mut []), None);
    assert_eq!(lp.next(Mode::Wait, &mut []), Some(E::Timer { key: 1 }));
}

#[test]
fn signals_coalesce_and_keep_their_keys() {
    let (_g, o, mut lp) = make(0);
    let (a, b) = (o.signal().unwrap(), o.signal().unwrap());
    let (_wa, _wb) = (lp.watch(&a, 1).unwrap(), lp.watch(&b, 2).unwrap());
    a.raise(); a.raise(); b.raise();
    assert_eq!(lp.next(Mode::Poll, &mut []), Some(E::Ready { key: 1, why: Why::Raised }));
    assert_eq!(lp.next(Mode::Poll, &mut []), Some(E::Ready { key: 2, why: Why::Raised }));
    assert_eq!(lp.next(Mode::Poll, &mut []), None);
}

#[test]
fn loops_own_keys_are_refused() {
    let (_g, o, lp) = make(0);
    let s = o.signal().unwrap();
    assert_eq!(lp.watch(&s, wait::RESERVED).err(), Some(Refused::OutOfRange));
    assert_eq!(lp.watch(&s, u64::MAX).err(), Some(Refused::OutOfRange));
    assert!(lp.watch(&s, wait::RESERVED - 1).is_ok());
}

#[test]
fn another_thread_can_wake_a_sleeping_loop() {
    let (_g, _o, mut lp) = make(0);
    let w = lp.waker().unwrap();
    thread::scope(|t| {
        t.spawn(|| { thread::sleep(Duration::from_millis(30)); w.wake(); w.wake(); });
        let at = soon(&lp);
        assert_eq!(lp.next(at, &mut []), Some(E::Woken));
    });
    // They coalesce, so at most one more.
    let again = lp.next(Mode::Poll, &mut []);
    assert!(again.is_none() || again == Some(E::Woken));
    assert_eq!(lp.next(Mode::Poll, &mut []), None);
}

#[test]
fn a_flood_of_raises_cannot_hold_off_a_timer() {
    let (_g, o, mut lp) = make(4);
    let s = o.signal().unwrap();
    let _w = lp.watch(&s, 1).unwrap();
    let stop = AtomicBool::new(false);
    thread::scope(|t| {
        t.spawn(|| while !stop.load(Ordering::Relaxed) { s.raise() });
        let at = lp.now().after(20_000_000);
        lp.timers().set(at, 0, 9).unwrap();
        let give_up = lp.now().after(10 * SECOND);
        loop {
            assert!(lp.now() < give_up, "starved");
            if lp.next(Mode::Wait, &mut []) == Some(E::Timer { key: 9 }) { break }
        }
        stop.store(true, Ordering::Relaxed);
    });
}

#[test]
fn a_timer_that_keeps_setting_itself_cannot_hold_off_a_source() {
    let (_g, o, mut lp) = make(4);
    let s = o.signal().unwrap();
    let _w = lp.watch(&s, 1).unwrap();
    lp.timers().set(Instant(0), 0, 5).unwrap();
    // The raise has to come once the timer is going, or the first look finds it.
    for n in 0..1000 {
        match lp.next(Mode::Wait, &mut []) {
            Some(E::Timer { .. }) => {
                lp.timers().set(Instant(0), 0, 5).unwrap();
                if n == 3 { s.raise() }
            }
            Some(E::Ready { key: 1, .. }) => { assert!(n < 8, "held off for {n} turns"); return }
            e => panic!("{e:?}"),
        }
    }
    panic!("starved");
}

struct Fake { busy: bool, armed: u32, woken: u32 }
impl Sleeper for Fake {
    fn may_sleep(&mut self) -> bool { if !self.busy { self.armed += 1 } !self.busy }
    fn woke(&mut self) { self.woken += 1 }
}

#[test]
fn every_sleeper_told_of_a_sleep_is_told_of_the_wake() {
    let (_g, _o, mut lp) = make(0);
    let (mut a, mut b, mut c) = (Fake { busy: false, armed: 0, woken: 0 }, Fake { busy: true, armed: 0, woken: 0 }, Fake { busy: false, armed: 0, woken: 0 });
    let at = lp.now().after(1_000_000);
    assert_eq!(lp.next(Mode::WaitUntil(at), &mut [&mut a, &mut b, &mut c]), Some(E::Session(1)));
    assert_eq!((a.armed, a.woken), (1, 1), "woken again, because nobody slept");
    b.busy = false;
    assert_eq!(lp.next(Mode::WaitUntil(at), &mut [&mut a, &mut b, &mut c]), None);
    // `c` wasn't reached the first time, and is asked first the second.
    assert_eq!((a.armed, a.woken, b.armed, b.woken, c.armed, c.woken), (2, 2, 1, 1, 1, 1));
}

#[test]
fn a_busy_session_cannot_hide_another() {
    let (_g, _o, mut lp) = make(0);
    let (mut a, mut b) = (Fake { busy: true, armed: 0, woken: 0 }, Fake { busy: true, armed: 0, woken: 0 });
    for want in [0, 1, 0, 1] { assert_eq!(lp.next(Mode::Wait, &mut [&mut a, &mut b]), Some(E::Session(want))) }
}

#[test]
fn a_busy_session_cannot_hold_off_a_source() {
    let (_g, o, mut lp) = make(0);
    let s = o.signal().unwrap();
    let _w = lp.watch(&s, 1).unwrap();
    let mut a = Fake { busy: true, armed: 0, woken: 0 };
    assert_eq!(lp.next(Mode::Wait, &mut [&mut a]), Some(E::Session(0)));
    s.raise();
    assert_eq!(lp.next(Mode::Wait, &mut [&mut a]), Some(E::Ready { key: 1, why: Why::Raised }));
}

// ---- Notes -------------------------------------------------------------------

/// A child with a loop, and its parent's `NoteSender`, on a thread each. `child`
/// starts only when the notes are open, and `parent` gets a way to say go.
fn notes(parent: impl FnOnce(NoteSender, &Own<Plain>) + Send, child: impl FnOnce(&mut Loop) + Send) {
    let _g = KERNEL.lock().unwrap_or_else(|e| e.into_inner());
    domain();
    let o = own();
    let (to, server) = o.endpoint::<OpenNotes>().unwrap();
    thread::scope(|t| {
        t.spawn(move || {
            domain();
            let o = own();
            parent(NoteSender::accept(&o, server.recv().unwrap()).ok().unwrap(), &o);
            std::mem::forget(server);
        });
        t.spawn(move || {
            domain();
            let o = own();
            let mut lp = Loop::new(&o, clock(), 4, 0).unwrap();
            lp.notes(&o, &to).ok().unwrap();
            child(&mut lp);
            std::mem::forget((lp, to));
        });
    });
}

#[test]
fn a_note_wakes_a_sleeping_loop_and_several_all_arrive() {
    let (go, ready) = std::sync::mpsc::channel::<()>();
    notes(move |mut n, _| {
        ready.recv().unwrap();
        // Long enough that the child is really asleep.
        thread::sleep(Duration::from_millis(50));
        assert_eq!(n.post("interrupt"), Ok(Posted::Sent));
        assert_eq!(n.post("hangup"), Ok(Posted::Sent));
        assert_eq!(n.post(&"é".repeat(32)), Ok(Posted::Sent));
        assert_eq!(n.post(&"x".repeat(65)), Err(Refused::OutOfRange));
        std::mem::forget(n);
    }, move |lp| {
        go.send(()).unwrap();
        let start = lp.now();
        let mut got = vec![];
        while got.len() < 3 {
            let at = soon(lp);
            match lp.next(at, &mut []).expect("stalled") { E::Note(n) => got.push(n.to_string()), e => panic!("{e:?}") }
        }
        // The next turn finds a note whatever happens, so arriving proves nothing.
        // It's being woken for it that has to be prompt.
        assert!(lp.now() < start.after(2 * SECOND), "slept through it");
        assert_eq!(got, ["interrupt", "hangup", &"é".repeat(32)]);
    });
}

/// The whole of V-22. Nobody here is reading, and the sender never blocks.
#[test]
fn a_domain_that_never_reads_holds_up_nobody() {
    let (done, finished) = std::sync::mpsc::channel::<()>();
    notes(move |mut n, _| {
        assert_eq!(n.post("interrupt"), Ok(Posted::Sent));
        assert_eq!(n.post("interrupt"), Ok(Posted::Coalesced), "one is as good as a thousand");
        for i in 1..NOTE_CELLS { assert_eq!(n.post(&format!("note {i}")), Ok(Posted::Sent)) }
        assert_eq!(n.post("interrupt"), Ok(Posted::Coalesced), "still waiting, with the ring full");
        assert_eq!(n.post("something new"), Err(Refused::Busy), "the parent's to decide");
        done.send(()).unwrap();
        std::mem::forget(n);
    }, move |_| finished.recv().unwrap());
}

#[test]
fn a_note_read_can_be_posted_again() {
    let (go, ready) = std::sync::mpsc::channel::<()>();
    let (read, seen) = std::sync::mpsc::channel::<()>();
    notes(move |mut n, _| {
        for _ in 0..100 {
            assert_eq!(n.post("interrupt"), Ok(Posted::Sent));
            go.send(()).unwrap();
            seen.recv().unwrap();
        }
        std::mem::forget(n);
    }, move |lp| {
        for _ in 0..100 {
            ready.recv().unwrap();
            let at = soon(lp);
            assert_eq!(lp.next(at, &mut []), Some(E::Note("interrupt")));
            read.send(()).unwrap();
        }
    });
}

/// A note is the parent's bytes. What can't be text is dropped, and the rest
/// still arrive. The parent's page is written directly, as a liar would.
#[test]
fn nonsense_in_the_ring_is_dropped() {
    let _g = KERNEL.lock().unwrap_or_else(|e| e.into_inner());
    domain();
    let o = own();
    let (to, server) = o.endpoint::<OpenNotes>().unwrap();
    let (sent, wrote) = std::sync::mpsc::channel::<()>();
    let server = &server;
    thread::scope(|t| {
        t.spawn(move || {
            domain();
            let o = own();
            let call = server.recv().unwrap();
            // A hand-made parent: its page is ours to write what we like in.
            let mine = o.shared(4096).unwrap();
            let child = o.shared(4096).unwrap();
            let view = mine.attenuate().unwrap();
            assert!(call.reply.send(NoteTerms { version: 1 }, (child, view)).is_ok());
            let page = mine.map_mine().unwrap().addr();
            let cell = |i: usize, len: u32, text: &[u8]| unsafe {
                let at = page.add(64 + i * 18);
                at.write_volatile(len);
                std::ptr::copy_nonoverlapping(text.as_ptr(), at.add(2) as *mut u8, text.len());
            };
            cell(0, 65, b"too long");
            cell(1, u32::MAX, b"far too long");
            cell(2, 2, &[0xff, 0xff]);
            cell(3, 2, b"ok");
            unsafe { page.write_volatile(4) };
            sent.send(()).unwrap();
            std::mem::forget(mine);
        });
        t.spawn(move || {
            domain();
            let o = own();
            let mut lp = Loop::new(&o, clock(), 4, 0).unwrap();
            lp.notes(&o, &to).ok().unwrap();
            wrote.recv().unwrap();
            assert_eq!(lp.next(Mode::Poll, &mut []), Some(E::Note("ok")));
            assert_eq!(lp.next(Mode::Poll, &mut []), None);
            std::mem::forget((lp, to));
        });
    });
}

// ---- Calls: a wake is an edge --------------------------------------------------

/// The control. Taking one call per wake strands the rest, so a test that drains
/// proves something, and `recv` on a wake is what this module's comment warns of.
#[test]
fn two_calls_can_make_one_wake() {
    let (_g, o, mut lp) = make(0);
    let (ep, srv) = o.endpoint::<P>().unwrap();
    let _w = lp.watch(&srv, 1).unwrap();
    thread::scope(|t| {
        for _ in 0..2 { t.spawn(|| { domain(); assert!(ep.call(N { v: 0 }, ()).is_ok()); }); }
        thread::sleep(Duration::from_millis(50));
        assert_eq!(lp.next(Mode::Poll, &mut []), Some(E::Ready { key: 1, why: Why::Call }));
        let c = srv.try_recv().unwrap().unwrap();
        assert!(c.reply.send(N { v: 0 }, ()).is_ok());
        assert_eq!(lp.next(Mode::Poll, &mut []), None, "no second wake, with a call queued");
        let c = srv.try_recv().unwrap().expect("but it's there");
        assert!(c.reply.send(N { v: 0 }, ()).is_ok());
        assert!(srv.try_recv().unwrap().is_none());
    });
}

/// A wake with nothing behind it must not block whoever answers it.
#[test]
fn a_call_withdrawn_by_death_leaves_a_wake_that_blocks_nobody() {
    let (_g, o, mut lp) = make(0);
    let (ep, srv) = o.endpoint::<P>().unwrap();
    let _w = lp.watch(&srv, 1).unwrap();
    thread::scope(|t| {
        let d = DOMAINS.fetch_add(1, Ordering::Relaxed);
        let ep = &ep;
        t.spawn(move || { sim_domain(d); assert!(ep.call(N { v: 0 }, ()).is_err()); });
        thread::sleep(Duration::from_millis(50));
        sim_kill(d);
    });
    assert_eq!(lp.next(Mode::Poll, &mut []), Some(E::Ready { key: 1, why: Why::Call }));
    assert!(srv.try_recv().unwrap().is_none());
}

/// Callers in a crowd, some killed mid-call. Every call that lives is answered,
/// and the server never stops: edge, drain, sleep, nothing stranded.
#[test]
fn a_crowd_of_callers_with_deaths_strands_nobody() {
    const CALLERS: usize = 8;
    const CALLS: u32 = 2_000;
    let (_g, o, mut lp) = make(0);
    let (ep, srv) = o.endpoint::<P>().unwrap();
    let _w = lp.watch(&srv, 1).unwrap();
    let (finished, answered, failed) = (AtomicUsize::new(0), AtomicUsize::new(0), AtomicUsize::new(0));
    thread::scope(|t| {
        for n in 0..CALLERS {
            let d = DOMAINS.fetch_add(1, Ordering::Relaxed);
            let (ep, finished, answered, failed) = (&ep, &finished, &answered, &failed);
            t.spawn(move || {
                sim_domain(d);
                for i in 0..CALLS {
                    match ep.call(N { v: i }, ()) {
                        Ok((r, ())) => { assert_eq!(r.v, i + 1); answered.fetch_add(1, Ordering::Relaxed); }
                        Err(_) => { failed.fetch_add(1, Ordering::Relaxed); }
                    }
                }
                finished.fetch_add(1, Ordering::Relaxed);
                let _ = n;
            });
            // Half of them die, at once, with whatever they had queued.
            if n % 2 == 1 { t.spawn(move || { thread::sleep(Duration::from_millis(1 + n as u64)); sim_kill(d) }); }
        }
        while finished.load(Ordering::Relaxed) < CALLERS {
            let at = lp.now().after(SECOND / 2);
            match lp.next(Mode::WaitUntil(at), &mut []) {
                Some(E::Ready { key: 1, why: Why::Call }) => {
                    while let Some(c) = srv.try_recv().unwrap() { let v = c.req.v; let _ = c.reply.send(N { v: v + 1 }, ()); }
                }
                None => assert!(finished.load(Ordering::Relaxed) == CALLERS, "stranded: a caller waits and nobody woke"),
                e => panic!("{e:?}"),
            }
        }
    });
    assert_eq!(answered.load(Ordering::Relaxed) + failed.load(Ordering::Relaxed), CALLERS * CALLS as usize);
    assert!(answered.load(Ordering::Relaxed) >= CALLERS / 2 * CALLS as usize, "the living were all answered");
}

// ---- Gifts and death -----------------------------------------------------------

struct Gifted;
impl Protocol for Gifted { const ID: u64 = 0x78; type Req = N; type Rep = N; type Gives = (); type Gets = Raiser; }

/// A reply's gift moves when the reply is made, into the slot the call set aside
/// (`lease::ipc`). So a server dying straight after can't take it back. The race is
/// narrow, which is why this goes round so many times.
#[test]
fn a_gift_in_a_reply_outlives_the_server_that_sent_it() {
    let _g = KERNEL.lock().unwrap_or_else(|e| e.into_inner());
    for _ in 0..3000 {
        domain();
        let o = own();
        let (ep, srv) = o.endpoint::<Gifted>().unwrap();
        let d = DOMAINS.fetch_add(1, Ordering::Relaxed);
        thread::scope(|t| {
            let (ep, srv) = (&ep, &srv);
            t.spawn(move || {
                sim_domain(d);
                hw_adopt(srv.slot());
                let o = own();
                let gift = o.signal().unwrap().raiser().unwrap();
                let c = srv.recv().unwrap();
                assert!(c.reply.send(N { v: 1 }, gift).is_ok());
                sim_kill(d);
            });
            t.spawn(move || {
                domain();
                let (r, gift) = ep.call(N { v: 0 }, ()).ok().unwrap();
                assert_eq!(r.v, 1);
                gift.raise();
            });
        });
    }
}
