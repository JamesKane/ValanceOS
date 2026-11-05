//! A real session on the fake kernel, on real threads: the bootstrap a spawned
//! application needs (Q-3), the one wait (Q-5), a Link in each direction on
//! shared pages (Q-24), and a client killed with nothing of it left to run.
use qos::{*, hw::{sim_adopt, sim_domain, sim_kill}};
use std::{thread, time::Duration};

wire!(struct Hello { version: u32 });
wire!(struct Welcome { cells: u32 });
wire!(struct Num { value: u64 });
type Page = Memory<ReadOnly, Shared>;
struct Boot;
impl Protocol for Boot { const ID: u64 = 0xb007; type Req = Hello; type Rep = Welcome; type Gives = (Page, Raiser); type Gets = (Page, Raiser); }
struct Other;
impl Protocol for Other { const ID: u64 = 0x07e4; type Req = Hello; type Rep = Welcome; type Gives = (); type Gets = (); }

const WORDS: usize = 4096;
const CELLS: u32 = 8;
const COUNT: u64 = 200_000;
fn own() -> Own<CanSpawn> { unsafe { genesis::own(0) } }
fn clock() -> Clock { unsafe { genesis::clock(1 << 32) } }

/// Blocks until `link` has data, through the one wait.
fn await_data(link: &mut Link<Num, Num>, set: &WaitSet) {
    let mut out = [Ready::NONE; 4];
    if link.sleep_on_data().unwrap() { set.wait(None, &mut out); }
    link.awake();
}

fn server(srv: Server<Boot>, slot: u32) {
    sim_domain(1);
    sim_adopt(slot);
    let o = own();
    let set = o.wait_set(3).unwrap();
    let _calls = set.watch(&srv, 1).unwrap();
    let _gone = set.watch(&srv.senders(), 2).unwrap();
    let mut out = [Ready::NONE; 4];
    assert!(set.wait(None, &mut out) >= 1);
    assert_eq!(out[0].why(), Why::Call);

    // The client funded its own page and gave it to us, read-only.
    let call = srv.recv().unwrap();
    let (theirs, to_client) = call.gift.unwrap();
    let mine = o.shared(WORDS).unwrap();
    let wake = o.signal().unwrap();
    let _data = set.watch(&wake, 3).unwrap();
    let gift = (mine.attenuate().unwrap(), wake.raiser().unwrap());
    let mut link: Link<Num, Num> = Link::open(mine.map_mine().unwrap(), theirs.map_theirs().unwrap(), CELLS, CELLS).unwrap();
    assert!(call.reply.send(Welcome { cells: CELLS }, gift).is_ok());

    let (mut n, mut gone) = (0u64, false);
    while !gone {
        match link.recv(&to_client).unwrap() {
            Some(v) => {
                n += 1;
                let reply = Num { value: v.value + 1 };
                loop {
                    match link.send(reply, &to_client) {
                        Ok(()) => break,
                        Err(Refused::Busy) => {
                            if link.sleep_on_space().unwrap() { set.wait(Some(clock().now().after(1_000_000)), &mut out); }
                            link.awake();
                        }
                        Err(e) => panic!("{e:?}"),
                    }
                }
            }
            None => {
                let safe = link.sleep_on_data().unwrap();
                if safe {
                    let k = set.wait(None, &mut out);
                    gone = out[..k].iter().any(|r| r.why() == Why::NoSenders);
                }
                link.awake();
            }
        }
    }
    assert_eq!(n, COUNT, "every message arrived");
    println!("server: {n} messages, then told the client had gone");
    std::mem::forget(link);
}

fn client(boot: Endpoint<Boot>) {
    sim_domain(2);
    sim_adopt(boot.slot());
    let o = own();
    let mine = o.shared(WORDS).unwrap();
    let wake = o.signal().unwrap();
    let set = o.wait_set(1).unwrap();
    let _w = set.watch(&wake, 1).unwrap();

    // All this application was given is `boot`. Everything else arrives here.
    let gift = (mine.attenuate().unwrap(), wake.raiser().unwrap());
    let Ok((hi, (theirs, to_server))) = boot.call(Hello { version: 1 }, gift) else { panic!("bootstrap failed") };
    let mut link: Link<Num, Num> = Link::open(mine.map_mine().unwrap(), theirs.map_theirs().unwrap(), hi.cells, hi.cells).unwrap();

    let (mut sent, mut got) = (0, 0);
    while got < COUNT {
        while sent < COUNT {
            match link.send(Num { value: sent }, &to_server) {
                Ok(()) => sent += 1,
                Err(Refused::Busy) => break,
                Err(e) => panic!("{e:?}"),
            }
        }
        match link.recv(&to_server).unwrap() {
            Some(v) => { assert_eq!(v.value, got + 1, "in order, and intact"); got += 1 }
            None => await_data(&mut link, &set),
        }
    }
    println!("client: {got} echoed in order");
    // A killed domain runs nothing: every capability stays open until the
    // kernel closes it. So no safety here may rest on `Drop`.
    std::mem::forget((boot, wake, set, _w, link, to_server, mine));
}

fn session() {
    sim_domain(9);
    let (boot, srv) = own().endpoint::<Boot>().unwrap();
    // Spawned application: its boot Endpoint moves into its domain.
    let slot = srv.slot();
    let s = thread::spawn(move || server(srv, slot));
    let c = thread::spawn(move || { client(boot); });
    c.join().unwrap();
    thread::sleep(Duration::from_millis(20));
    sim_kill(2);
    s.join().unwrap();
}

/// A deadline passes, a set holds what it paid for, and watching what already
/// happened still tells you.
fn the_wait() {
    sim_domain(3);
    let o = own();
    let set = o.wait_set(2).unwrap();
    let mut out = [Ready::NONE; 2];
    let c = clock();
    let t = c.now();
    assert_eq!(set.wait(Some(t.after(5_000_000)), &mut out), 0, "nothing ready");
    assert!(c.now() >= t.after(5_000_000), "and the deadline was honoured");

    let (a, b) = (o.signal().unwrap(), o.signal().unwrap());
    let wa = set.watch(&a, 10).unwrap();
    let _wb = set.watch(&b, 11).unwrap();
    assert!(matches!(set.watch(&a, 12), Err(Refused::Busy)), "bounded: a full set refuses");

    for _ in 0..1000 { a.raise() }
    assert_eq!(set.wait(None, &mut out), 1, "a thousand raises coalesce to one");
    assert_eq!((out[0].key, out[0].why()), (10, Why::Raised));
    assert_eq!(set.wait(Some(c.now()), &mut out), 0, "and it was delivered once");

    a.raise();
    drop(wa);
    assert_eq!(set.wait(Some(c.now()), &mut out), 0, "leaving the set takes its entry too");

    let (e, s) = o.endpoint::<Other>().unwrap();
    drop(e);
    let late = o.wait_set(1).unwrap();
    let _w = late.watch(&s.senders(), 5).unwrap();
    assert_eq!(late.wait(Some(c.now()), &mut out), 1, "a notice that already happened isn't missed");
    assert_eq!(out[0].why(), Why::NoSenders);
    println!("wait: ok");
}

/// What a failed call does with what it was given, and what a server does with
/// what it can't use.
fn the_calls() {
    sim_domain(4);
    let o = own();
    let page = || o.shared(WORDS).unwrap().attenuate().unwrap();
    let raiser = || o.signal().unwrap().raiser().unwrap();

    // The gift comes back when nobody's there.
    let (e, s) = o.endpoint::<Boot>().unwrap();
    drop(s);
    let Err(f) = e.call(Hello { version: 1 }, (page(), raiser())) else { panic!("no server") };
    assert_eq!(f.why, Refused::Gone);
    assert!(f.gift.is_some(), "the gift came back");

    // A dropped reply answers Gone: the caller isn't left blocked.
    let (e, s) = o.endpoint::<Other>().unwrap();
    let t = thread::spawn(move || { sim_domain(5); let c = s.recv().unwrap(); drop(c.reply); std::mem::forget(s); });
    assert_eq!(e.call(Hello { version: 1 }, ()).err().map(|f| f.why), Some(Refused::Gone));
    t.join().unwrap();

    // A server's death answers its callers.
    let (e, s) = o.endpoint::<Other>().unwrap();
    let t = thread::spawn(move || { sim_domain(6); let c = s.recv().unwrap(); std::mem::forget((c, s)); });
    let killer = thread::spawn(|| { thread::sleep(Duration::from_millis(20)); sim_kill(6); });
    assert_eq!(e.call(Hello { version: 1 }, ()).err().map(|f| f.why), Some(Refused::Gone));
    t.join().unwrap();
    killer.join().unwrap();

    // A hostile client sends an Endpoint where a page was promised. The server
    // gets `Mismatch` and answers: it isn't wedged, and it didn't panic.
    struct Liar;
    impl Protocol for Liar { const ID: u64 = 0xb007; type Req = Hello; type Rep = Welcome; type Gives = (Endpoint<Other>, Raiser); type Gets = (); }
    let (honest, s) = o.endpoint::<Boot>().unwrap();
    let liar: Endpoint<Liar> = unsafe { genesis::endpoint(honest_slot(honest)) };
    let (wrong, _ws) = o.endpoint::<Other>().unwrap();
    let t = thread::spawn(move || {
        sim_domain(7);
        let c = s.recv().unwrap();
        assert!(matches!(c.gift, Err(Refused::Mismatch)));
        let _ = c.reply;   // the protocol can't be answered honestly: drop it
        std::mem::forget(s);
    });
    assert!(liar.call(Hello { version: 1 }, (wrong, raiser())).is_err());
    t.join().unwrap();

    // Asking for more than was given fails: the kernel states the right, so
    // a read-only page can't be claimed as a writable one.
    struct Greedy;
    impl Protocol for Greedy { const ID: u64 = 0x63ed; type Req = Hello; type Rep = Welcome; type Gives = Memory<Full, Shared>; type Gets = (); }
    struct Claims;
    impl Protocol for Claims { const ID: u64 = 0x63ed; type Req = Hello; type Rep = Welcome; type Gives = Page; type Gets = (); }
    let (e, s) = o.endpoint::<Greedy>().unwrap();
    let claims: Endpoint<Claims> = unsafe { genesis::endpoint({ use qos::One; let n = e.slot(); One::sent(e); n }) };
    let t = thread::spawn(move || {
        sim_domain(7);
        let c = s.recv().unwrap();
        assert!(matches!(c.gift, Err(Refused::Mismatch)), "read-only can't become writable");
        assert!(c.reply.send(Welcome { cells: 0 }, ()).is_ok());
        std::mem::forget(s);
    });
    assert!(claims.call(Hello { version: 1 }, page()).is_ok());
    t.join().unwrap();
    println!("calls: ok");
}
fn honest_slot(e: Endpoint<Boot>) -> u32 { use qos::One; let s = e.slot(); One::sent(e); s }

/// A peer's page is its own, so its numbers can be anything. None may reach
/// past the Link, and each is refused.
fn hostile() {
    sim_domain(8);
    let o = own();
    let mine = o.shared(WORDS).unwrap();
    let theirs = o.shared(WORDS).unwrap();
    let peer = o.signal().unwrap().raiser().unwrap();
    let writes = theirs.map_mine().unwrap();
    let raw = writes.addr();   // the peer's own pen
    let mut l: Link<Num, Num> = Link::open(mine.map_mine().unwrap(), theirs.attenuate().unwrap().map_theirs().unwrap(), CELLS, CELLS).unwrap();
    for bad in [9u32, u32::MAX, 1 << 31, 0x8000_0001] {
        unsafe { raw.write_volatile(bad) };
        assert_eq!(l.recv(&peer).err(), Some(Refused::Corrupt), "head {bad:#x}");
        assert_eq!(l.sleep_on_data().err(), Some(Refused::Corrupt));
    }
    unsafe { raw.write_volatile(0) };
    for bad in [1u32, 100, u32::MAX - 8] {
        unsafe { raw.add(16).write_volatile(bad) };
        assert_eq!(l.send(Num { value: 0 }, &peer).err(), Some(Refused::Corrupt), "tail {bad:#x}");
    }
    unsafe { raw.add(16).write_volatile(0) };
    // Sizes are checked before anything is reached.
    let fresh = |w| o.shared(w).unwrap();
    let open = |w, c: u32| Link::<Num, Num>::open(fresh(w).map_mine().unwrap(), fresh(w).attenuate().unwrap().map_theirs().unwrap(), c, c).err();
    assert_eq!(open(64, 1), Some(Refused::OutOfRange), "no room for a cell");
    assert_eq!(open(WORDS, 3), Some(Refused::OutOfRange), "not a power of two");
    assert_eq!(open(WORDS, 0), Some(Refused::OutOfRange));
    assert_eq!(open(WORDS, 1 << 31), Some(Refused::OutOfRange));
    println!("hostile: ok");
}

fn main() {
    the_wait();
    the_calls();
    hostile();
    let t = std::time::Instant::now();
    session();
    println!("session ok, {COUNT} round trips in {:?}", t.elapsed());
}
