//! `vcore::session` where the checker can't reach: whole messages over several
//! cells, a hostile peer's bytes, what allocates, and real sessions on the fake
//! kernel, with real threads, capabilities and deaths.
use qos::{*, hw::{sim_adopt, sim_domain, sim_kill}};
use std::{alloc::{GlobalAlloc, Layout, System}, cell::{Cell as Local, RefCell}, collections::VecDeque, rc::Rc,
          sync::{Mutex, atomic::{AtomicU64, Ordering}}, thread};
use vcore::{session::{*, Event, deposits::Deposits, link::*, wire::{*, Cell, Class}}, wait::{self, Loop, Mode}};

// ---- Counting allocations, on this thread only ------------------------------

std::thread_local! { static ALLOCATED: Local<usize> = const { Local::new(0) }; }
struct Counting;
unsafe impl GlobalAlloc for Counting {
    unsafe fn alloc(&self, l: Layout) -> *mut u8 { ALLOCATED.set(ALLOCATED.get() + 1); unsafe { System.alloc(l) } }
    unsafe fn dealloc(&self, p: *mut u8, l: Layout) { unsafe { System.dealloc(p, l) } }
    unsafe fn realloc(&self, p: *mut u8, l: Layout, n: usize) -> *mut u8 { ALLOCATED.set(ALLOCATED.get() + 1); unsafe { System.realloc(p, l, n) } }
}
#[global_allocator]
static COUNTING: Counting = Counting;
fn allocations(f: impl FnOnce()) -> usize {
    let before = ALLOCATED.get();
    f();
    ALLOCATED.get() - before
}

// ---- A ring with no kernel --------------------------------------------------

type Both = Rc<RefCell<[VecDeque<Cell>; 2]>>;
struct End { both: Both, me: usize, cap: usize }
impl Cells for End {
    fn capacity(&self) -> u32 { self.cap as u32 }
    fn room(&mut self) -> Result<u32, Violation> { Ok((self.cap - self.both.borrow()[self.me].len()) as u32) }
    fn push(&mut self, c: Cell) -> Result<(), Violation> { self.both.borrow_mut()[self.me].push_back(c); Ok(()) }
    fn pop(&mut self) -> Result<Option<Cell>, Violation> { Ok(self.both.borrow_mut()[1 - self.me].pop_front()) }
}
fn rings(cap: usize) -> (End, End) {
    let both: Both = Rc::new(RefCell::new([VecDeque::with_capacity(cap), VecDeque::with_capacity(cap)]));
    (End { both: both.clone(), me: 0, cap }, End { both, me: 1, cap })
}
fn pair(cap: usize, l: Limits) -> (Session<End>, Session<End>) {
    let (a, b) = rings(cap);
    (Session::new(Side::Client, l, a).unwrap(), Session::new(Side::Service, l, b).unwrap())
}
/// A peer's message, whatever it says. `body` follows the header.
fn raw(ring: &End, h: Header, body: &[u8]) {
    let mut b = vec![0u8; HEADER_BYTES];
    h.encode(&mut b);
    b.extend_from_slice(body);
    for c in b.chunks(CELL_BYTES) { ring.both.borrow_mut()[0].push_back(pack(c)) }
}
const SMALL: Limits = Limits { max_message: 256, reliable: 2, coalesced: 1, calls: 1, objects: 2 };

// ---- The protocol, past what the checker's model can hold -------------------

#[test]
fn a_message_goes_whole_and_arrives_in_parts() {
    let (mut c, mut s) = pair(4, SMALL);
    let body: Vec<u8> = (0..200).map(|i| i as u8).collect();
    c.send(0, 9, &[], &body).unwrap();
    c.flush().unwrap();
    // 224 bytes is four cells. Take them away and put them back one at a time.
    let cells: Vec<Cell> = c.ring().both.borrow_mut()[0].drain(..).collect();
    assert_eq!(cells.len(), 4);
    for cell in &cells[..3] {
        c.ring().both.borrow_mut()[0].push_back(*cell);
        assert!(s.next().unwrap().is_none(), "nothing until it's whole");
    }
    c.ring().both.borrow_mut()[0].push_back(cells[3]);
    match s.next().unwrap() {
        Some(Event::Request { opcode: 9, body: b, .. }) => assert_eq!(b, &body[..]),
        e => panic!("{e:?}"),
    }
}

#[test]
fn a_message_never_goes_in_part() {
    let (mut c, _s) = pair(4, SMALL);
    c.send(0, 9, &[], &[0; 40]).unwrap();
    c.send(0, 9, &[], &[0; 100]).unwrap();
    c.flush().unwrap();
    // One cell and two, of four.
    assert_eq!(c.ring().both.borrow()[0].len(), 3);
    c.send(0, 9, &[], &[0; 100]).unwrap();
    c.flush().unwrap();
    assert_eq!(c.ring().both.borrow()[0].len(), 3, "two cells don't fit in the one that's left");
    assert!(c.backlog());
}

#[test]
fn too_big_and_full_are_errors_not_drops() {
    let (mut c, _s) = pair(4, SMALL);
    assert_eq!(c.send(0, 9, &[], &[0; 256]), Err(Error::TooBig));
    c.send(0, 9, &[], &[]).unwrap();
    c.send(0, 9, &[], &[]).unwrap();
    assert_eq!(c.send(0, 9, &[], &[]), Err(Error::WouldBlock));
}

/// The checker's peers are honest, so it can't see this one. A client that goes
/// on calling as each reply is queued, reading none, is past the agreed limit.
#[test]
fn calling_past_the_limit_ends_the_session_and_loses_no_reply() {
    let (mut c, mut s) = pair(4, SMALL);
    let call = |n| Header { object: 0, call: n, size: HEADER_BYTES as u32, opcode: 9, class: Class::Reliable, refs: 0 };
    raw(c.ring(), call(1), &[]);
    assert!(matches!(s.next(), Ok(Some(Event::Request { call: 1, .. }))));
    s.reply(0, 1, STATUS_OK, &[], &[]).unwrap();
    raw(c.ring(), call(2), &[]);
    assert_eq!(s.next().err(), Some(Error::Closed(Violation::Invalid)), "the first reply hasn't even left");
}

#[test]
fn a_call_is_allowed_again_once_its_reply_has_left() {
    let (mut c, mut s) = pair(4, SMALL);
    let call = |n| Header { object: 0, call: n, size: HEADER_BYTES as u32, opcode: 9, class: Class::Reliable, refs: 0 };
    for n in 1..100 {
        raw(c.ring(), call(n), &[]);
        assert!(matches!(s.next(), Ok(Some(Event::Request { .. }))));
        s.reply(0, n, STATUS_OK, &[], &[]).unwrap();
        s.flush().unwrap();
        c.ring().both.borrow_mut()[1].clear();
    }
}

/// Bytes from a peer that wants this to fall over. Nothing may panic, nothing
/// may allocate, and a session may only end with a violation.
#[test]
fn a_hostile_peer_gets_a_violation_and_nothing_else() {
    const OPS: [u16; 9] = [0, 1, 9, OP_RESERVED, 0xfff5, OP_RESET, OP_FAILED, OP_REPLY, 0x7777];
    let mut x = 0x9e37_79b9_7f4a_7c15u64;
    let mut rnd = move |n: u64| { x ^= x << 13; x ^= x >> 7; x ^= x << 17; x % n };
    let (mut delivered, mut closed) = (0, 0);
    let (peer, mine) = rings(8);
    let mut s = Session::new(Side::Service, SMALL, mine).unwrap();
    let mut cell = [0u8; CELL_BYTES];
    let spent = allocations(|| for _ in 0..500_000 {
        // Mostly plausible, because pure noise dies on the first check.
        cell.fill(0);
        let junk = rnd(50) == 0;
        let size = if junk { rnd(1 << 32) as u32 } else { 24 + rnd(240) as u32 };
        let h = Header { object: rnd(6), call: rnd(3), size, opcode: OPS[rnd(9) as usize], class: Class::Reliable, refs: rnd(4) as u8 };
        h.encode(&mut cell);
        if junk { cell[22] = rnd(4) as u8 }
        peer.both.borrow_mut()[0].push_back(pack(&cell));
        loop {
            let reply = match s.next() {
                Ok(None) => break,
                Err(Error::Closed(_)) => {
                    closed += 1;
                    peer.both.borrow_mut()[0].clear();
                    s = Session::new(Side::Service, SMALL, End { both: peer.both.clone(), me: 1, cap: 8 }).unwrap();
                    break
                }
                Err(e) => panic!("{e:?}"),
                Ok(Some(Event::Request { object, call, .. })) => { delivered += 1; (call != 0).then_some((object, call)) }
                Ok(Some(_)) => { delivered += 1; None }
            };
            if let Some((o, c)) = reply { let _ = s.reply(o, c, STATUS_OK, &[], &[]); }
            let _ = s.flush();
            peer.both.borrow_mut()[1].clear();
        }
    });
    assert!(delivered > 10_000 && closed > 1_000, "{delivered} delivered, {closed} closed: this has to reach both");
    // A new session after each close is the one thing here that allocates.
    assert!(spent <= closed * 16 + 16, "{spent} allocations for {closed} closes");
}

/// CDS 19.3: everything is allocated in `new`.
#[test]
fn nothing_allocates_after_new() {
    let limits = Limits { max_message: 256, reliable: 3, coalesced: 2, calls: 2, objects: 3 };
    let (mut c, mut s) = pair(8, limits);
    let add = |a: &mut [u8], b: &[u8]| a[0] = a[0].wrapping_add(b[0]);
    let (mut made, mut overflows) = (0, 0);
    let body = [7u8; 100];
    let spent = allocations(|| for round in 0..2_000u32 {
        let id = c.create(0, 1, &[1, 2], &[]).unwrap();
        c.flush().unwrap();
        let mut replies = [(0u64, 0u64); 2];
        let mut n = 0;
        while let Some(e) = s.next().unwrap() {
            match e {
                Event::Request { opcode: 1, body, .. } => {
                    let mut b = [0; 8];
                    b.copy_from_slice(&body[..8]);
                    let id = u64::from_le_bytes(b);
                    s.adopt(id).unwrap();
                    made += 1;
                    break
                }
                _ => panic!(),
            }
        }
        let call = c.call(id, 2, &[], &body).unwrap();
        c.flush().unwrap();
        while let Some(e) = s.next().unwrap() {
            if let Event::Request { object, call, .. } = e { replies[n] = (object, call); n += 1 }
        }
        assert_eq!(replies[0], (id, call));
        s.reply(id, call, STATUS_OK, &[], &body).unwrap();
        s.state(id, 3, 0, &[1]).unwrap();
        s.state(id, 3, 0, &[2]).unwrap();
        s.accumulate(id, 4, 0, &[1], add).unwrap();
        s.accumulate(id, 4, 0, &[1], add).unwrap();
        // Past the Reliable limit, every few rounds.
        if round % 4 == 0 { for _ in 0..5 { s.send(id, 5, &[], &body).unwrap() } overflows += 1 }
        while s.backlog() {
            s.flush().unwrap();
            while let Some(e) = c.next().unwrap() { if let Event::Reply { status, .. } = e { assert_eq!(status, STATUS_OK) } }
        }
        while c.next().unwrap().is_some() {}
        c.destroy(id).unwrap();
        c.flush().unwrap();
        while s.next().unwrap().is_some() {}
    });
    assert!(made == 2_000 && overflows == 500);
    assert_eq!(spent, 0, "CDS 19.3");
    // And this measure can see one.
    assert!(allocations(|| drop(std::hint::black_box(vec![1u8; 8]))) > 0);
}

#[test]
fn deposits_expire_count_and_are_never_reused() {
    let mut d = Deposits::new(2, 100).unwrap();
    let a = d.put('a', 0).unwrap();
    let b = d.put('b', 50).unwrap();
    assert_eq!(d.put('c', 0), Err('c'), "quota");
    assert_eq!(d.take(a), Some('a'));
    assert_eq!(d.take(a), None, "an unknown CapRef is a Tier 1 failure");
    let c = d.put('c', 60).unwrap();
    assert!(c != a && c != b);
    assert_eq!(d.expire(149), 0);
    assert_eq!(d.expire(150), 1);
    assert_eq!(d.take(b), None);
    assert_eq!(d.len(), 1);
}

// ---- Real sessions on the fake kernel ---------------------------------------

/// The fake kernel makes an Endpoint's two ends in two calls, so one at a time.
static KERNEL: Mutex<()> = Mutex::new(());
static DOMAINS: AtomicU64 = AtomicU64::new(100);
const BADGE: u64 = 0xbadd;
const LIMITS: Limits = Limits { max_message: 256, reliable: 4, coalesced: 2, calls: 1, objects: 4 };
/// A stall should fail, not hang, so nothing here waits for ever.
const PATIENCE: u64 = 10_000_000_000;

fn own() -> Own<Plain> { unsafe { genesis::own(0) } }
fn clock() -> Clock { unsafe { genesis::clock(1 << 32) } }
fn domain() -> u64 { let d = DOMAINS.fetch_add(1, Ordering::Relaxed); sim_domain(d); d }
fn soon() -> Mode { Mode::WaitUntil(clock().now().after(PATIENCE)) }
/// A capability to pass around.
fn token(o: &Own<Plain>) -> Received {
    let r = o.signal().unwrap().raiser().unwrap();
    let slot = r.slot();
    One::sent(r);
    unsafe { genesis::received(slot, 0) }
}

/// Runs both ends of one session, each in a domain and on a thread of its own.
fn session(cells: u32, deposits: usize, client: impl FnOnce(Client, &mut Loop, u64) + Send, service: impl FnOnce(Service, &mut Loop, u64) + Send) {
    let _one = KERNEL.lock().unwrap_or_else(|e| e.into_inner());
    sim_domain(1);
    let o = own();
    let (plain, srv) = o.endpoint::<OpenSession>().unwrap();
    let ep = srv.badged(BADGE).unwrap();
    drop(plain);
    thread::scope(|t| {
        t.spawn(move || {
            let d = domain();
            sim_adopt(srv.slot());
            let o = own();
            let call = srv.recv().unwrap();
            let s = Service::accept(&o, call, LIMITS, deposits, 1_000_000).ok().unwrap();
            assert_eq!(s.badge, BADGE, "the kernel's word for who opened this");
            let mut lp = Loop::new(&o, clock(), 3, 0).unwrap();
            let w = s.watch(lp.set(), 0).unwrap();
            service(s, &mut lp, d);
            std::mem::forget(w);
        });
        t.spawn(move || {
            let d = domain();
            sim_adopt(ep.slot());
            let o = own();
            let c = Client::connect(&o, &ep, cells, LIMITS).ok().unwrap();
            let mut lp = Loop::new(&o, clock(), 2, 0).unwrap();
            let w = c.watch(lp.set(), 0).unwrap();
            client(c, &mut lp, d);
            std::mem::forget(w);
        });
    });
}

/// Pumps a service until its client has gone, handing each request to `f`.
fn serve(s: &mut Service, lp: &mut Loop, mut f: impl FnMut(&mut Service, u64, u16, u64, &[u8], &[u8])) {
    let (mut refs, mut body) = ([0u8; 256], [0u8; 256]);
    loop {
        s.session.flush().unwrap();
        loop {
            let (object, opcode, call, r, b) = match s.session.next().unwrap() {
                None => break,
                Some(Event::Request { object, opcode, call, refs: r, body: b, .. }) => {
                    refs[..r.len()].copy_from_slice(r);
                    body[..b.len()].copy_from_slice(b);
                    (object, opcode, call, r.len(), b.len())
                }
                Some(_) => continue,
            };
            f(s, object, opcode, call, &refs[..r], &body[..b]);
            s.session.flush().unwrap();
        }
        match lp.next(soon(), &mut [s]).expect("stalled") {
            wait::Event::Session(_) | wait::Event::Ready { key: KEY_RING, .. } => {}
            wait::Event::Ready { key: KEY_DESK, .. } => s.serve_desk(clock().now().0).unwrap(),
            wait::Event::Ready { key: KEY_PEER, why } => { assert_eq!(why, Why::NoSenders); return }
            e => panic!("{e:?}"),
        }
    }
}

/// Pumps a client until `until` says so, with what's arrived.
fn pump(c: &mut Client, lp: &mut Loop, mut until: impl FnMut(&Event) -> bool) {
    loop {
        c.session.flush().unwrap();
        while let Some(e) = c.session.next().unwrap() { if until(&e) { return } }
        match lp.next(soon(), &mut [c]).expect("stalled") {
            wait::Event::Session(_) | wait::Event::Ready { key: KEY_RING, .. } => {}
            e => panic!("the service died? {e:?}"),
        }
    }
}

#[test]
fn a_session_carries_calls_of_every_size() {
    const N: u32 = 20_000;
    session(4, 2, |mut c, set, _| {
        let id = c.session.create(0, 1, &[], &[]).unwrap();
        for i in 0..N {
            let len = (i % 200) as usize;
            let body: Vec<u8> = (0..len).map(|b| (b as u32 + i) as u8).collect();
            let call = c.session.call(id, 2, &[], &body).unwrap();
            let mut seen = false;
            pump(&mut c, set, |e| match e {
                Event::Reply { call: n, status, body: b, .. } => {
                    assert_eq!((*n, *status), (call, STATUS_OK));
                    assert_eq!(*b, &body[..]);
                    seen = true;
                    true
                }
                e => panic!("{e:?}"),
            });
            assert!(seen);
        }
    }, |mut s, set, _| {
        let mut answered = 0;
        serve(&mut s, set, |s, object, opcode, call, _, body| match opcode {
            1 => { let mut b = [0; 8]; b.copy_from_slice(&body[..8]); s.session.adopt(u64::from_le_bytes(b)).unwrap() }
            _ => { s.session.reply(object, call, STATUS_OK, &[], body).unwrap(); answered += 1 }
        });
        assert_eq!(answered, N);
    });
}

/// With a two-cell message waiting and one cell free, nothing can happen until
/// the peer reads, so it has to be safe to sleep. If it isn't, a program spins.
#[test]
fn a_message_too_big_for_what_is_free_can_be_slept_on() {
    let (go, wait) = std::sync::mpsc::channel::<()>();
    session(4, 2, move |mut c, set, _| {
        for _ in 0..3 { c.session.send(0, 9, &[], &[]).unwrap() }
        c.session.send(0, 9, &[], &[0; 100]).unwrap();
        c.session.flush().unwrap();
        assert!(c.session.backlog());
        assert!(c.arm().unwrap(), "nothing to do until the peer reads");
        go.send(()).unwrap();
        // And the peer's reading has to wake this.
        c.awake();
        while c.session.backlog() {
            assert!(set.next(soon(), &mut [&mut c]).is_some(), "stalled");
            c.session.flush().unwrap();
        }
    }, move |mut s, set, _| {
        wait.recv().unwrap();
        let mut got = 0;
        serve(&mut s, set, |_, _, _, _, _, _| got += 1);
        assert_eq!(got, 4);
    });
}

#[test]
fn capabilities_cross_both_ways_and_a_refused_one_comes_back() {
    session(4, 1, |mut c, set, _| {
        let o = own();
        let first = c.deposit(token(&o)).ok().unwrap();
        // The quota is one, and that one is held.
        let (why, back) = c.deposit(token(&o)).err().unwrap();
        assert_eq!(why, Fail::Quota);
        let back = back.expect("a refused capability comes back");
        c.session.send(0, 9, &[first], &[]).unwrap();
        let mut reference = 0;
        pump(&mut c, set, |e| match e {
            Event::Request { opcode: 10, refs, .. } => { reference = cap_refs(refs).next().unwrap(); true }
            e => panic!("{e:?}"),
        });
        assert!(c.collect(reference).ok().unwrap().claim::<Raiser>().is_ok(), "the kernel says what it really is");
        assert_eq!(c.collect(reference).err(), Some(Fail::Unknown), "collected once");
        assert_eq!(c.collect(0xdead).err(), Some(Fail::Unknown));
        // Uncollected, it expires, and the quota is free again.
        let next = c.deposit(back).ok().unwrap();
        assert!(next != first && next != reference, "a CapRef is never reused");
        c.session.send(0, 11, &[], &[]).unwrap();
        pump(&mut c, set, |e| matches!(e, Event::Request { opcode: 12, .. }));
        assert_eq!(c.collect(next).err(), Some(Fail::Unknown));
    }, |mut s, set, _| {
        serve(&mut s, set, |s, _, opcode, _, refs, _| match opcode {
            9 => {
                let cap = s.deposits.take(cap_refs(refs).next().unwrap()).expect("deposited first");
                let r = s.deposits.put(cap, 0).ok().unwrap();
                s.session.send(0, 10, &[r], &[]).unwrap();
            }
            _ => {
                assert_eq!(s.deposits.expire(u64::MAX), 1);
                s.session.send(0, 12, &[], &[]).unwrap();
            }
        });
    });
}

#[test]
fn a_service_hears_its_client_die() {
    session(4, 1, |c, _, d| {
        // Nothing of the client's runs after this: no `Drop` helps.
        std::mem::forget(c);
        sim_kill(d);
    }, |mut s, set, _| serve(&mut s, set, |_, _, _, _, _, _| panic!()));
}

/// The wake for a call outlives the call. A service that answered it by
/// blocking would hang here, and a client could do that on purpose.
#[test]
fn a_client_dying_at_the_desk_cannot_wedge_its_service() {
    session(4, 1, |c, _, d| {
        let o = own();
        thread::scope(|t| {
            t.spawn(|| { thread::sleep(std::time::Duration::from_millis(50)); sim_kill(d) });
            assert!(c.deposit(token(&o)).is_err());
        });
        std::mem::forget(c);
    }, |mut s, lp, _| {
        thread::sleep(std::time::Duration::from_millis(150));
        serve(&mut s, lp, |_, _, _, _, _, _| panic!());
    });
}

#[test]
fn a_client_hears_its_service_die_and_keeps_its_gift() {
    let (dead, told) = std::sync::mpsc::channel::<()>();
    session(4, 1, move |c, set, _| {
        told.recv().unwrap();
        assert_eq!(set.next(soon(), &mut []), Some(wait::Event::Ready { key: KEY_PEER, why: Why::ServerGone }), "CDS 16.5 rests on this");
        let (why, back) = c.deposit(token(&own())).err().unwrap();
        assert_eq!(why, Fail::Refused(Refused::Gone));
        assert!(back.is_some(), "it never left");
        std::mem::forget(c);
    }, move |s, _, d| {
        std::mem::forget(s);
        sim_kill(d);
        dead.send(()).unwrap();
    });
}

/// A client can ask badly in many ways. Each ends its own call, with an answer,
/// and the service is still there for the next.
#[test]
fn a_bad_open_is_answered_and_wedges_nothing() {
    let _one = KERNEL.lock().unwrap_or_else(|e| e.into_inner());
    sim_domain(1);
    let o = own();
    let (ep, srv) = o.endpoint::<OpenSession>().unwrap();
    thread::scope(|t| {
        t.spawn(|| {
            domain();
            sim_adopt(srv.slot());
            let o = own();
            let mut why = vec![];
            for _ in 0..4 { why.push(Service::accept(&o, srv.recv().unwrap(), LIMITS, 1, 1).err()) }
            assert_eq!(why[0], Some(Fail::Version));
            assert_eq!(why[1], Some(Fail::Limits), "three cells isn't a ring");
            assert_eq!(why[2], Some(Fail::Refused(Refused::OutOfRange)), "the page is smaller than it says");
            assert_eq!(why[3], None);
        });
        t.spawn(|| {
            domain();
            sim_adopt(ep.slot());
            let o = own();
            let open = |version, cells, words| {
                let page = o.shared(words).unwrap();
                let wake = o.signal().unwrap();
                let gift = (page.attenuate().unwrap(), wake.raiser().unwrap());
                ep.call(Open { version, cells }, gift).err().map(|f| f.why)
            };
            assert_eq!(open(99, 4, 4096), Some(Refused::Gone));
            assert_eq!(open(VERSION, 3, 4096), Some(Refused::Gone));
            assert_eq!(open(VERSION, 4, 8), Some(Refused::Gone));
            assert!(Client::connect(&o, &ep, 4, LIMITS).is_ok());
        });
    });
}

/// A peer can't write this side's numbers, only lie in its own page. Claiming
/// more than a ring can hold is the one violation a ring has (CDS 6.9).
#[test]
fn a_peer_that_lies_in_its_page_ends_only_its_session() {
    let _one = KERNEL.lock().unwrap_or_else(|e| e.into_inner());
    sim_domain(1);
    let o = own();
    let (ep, srv) = o.endpoint::<OpenSession>().unwrap();
    let ep = &ep;
    let (lied, told) = std::sync::mpsc::channel::<()>();
    // The lie has to come after the first look, or that look finds it.
    let (looked, seen) = std::sync::mpsc::channel::<()>();
    let srv = &srv;
    thread::scope(|t| {
        t.spawn(move || {
            domain();
            sim_adopt(srv.slot());
            let o = own();
            let mut s = Service::accept(&o, srv.recv().unwrap(), LIMITS, 1, 1).ok().unwrap();
            assert!(s.session.next().unwrap().is_none());
            looked.send(()).unwrap();
            told.recv().unwrap();
            assert_eq!(s.session.next().err(), Some(Error::Closed(Violation::Ring)));
            assert_eq!(s.session.closed(), Some(Violation::Ring));
            assert_eq!(s.session.send(0, 9, &[], &[]), Err(Error::Closed(Violation::Ring)), "it stays ended");
        });
        t.spawn(move || {
            domain();
            sim_adopt(ep.slot());
            let o = own();
            let page = o.shared(4096).unwrap();
            let wake = o.signal().unwrap();
            let gift = (page.attenuate().unwrap(), wake.raiser().unwrap());
            assert!(ep.call(Open { version: VERSION, cells: 4 }, gift).is_ok());
            seen.recv().unwrap();
            unsafe { page.map_mine().unwrap().addr().write_volatile(1000) };
            lied.send(()).unwrap();
        });
    });
}
