//! Explores every interleaving of two real `vcore` sessions on a small ring,
//! in several small shapes, because one shape with every budget at once is too
//! big to finish: see `README.md`.
//!
//! The protocol is the shipped code, compiled with its flaws available. The
//! environment plays a client and a service doing everything they're allowed
//! to, in any order, and keeps its own ledger. The property that matters most:
//! two honest peers can race however they like, and no session ever closes.
use std::collections::{HashMap, HashSet, VecDeque};
use std::hash::{Hash, Hasher};
use std::sync::atomic::{AtomicUsize, Ordering::Relaxed};
use vcore::session::{wire::*, *};

const CAP: usize = 1;
const LIMITS: Limits = Limits { max_message: 64, reliable: 2, coalesced: 1, calls: 1, objects: 2 };

/// What the world may do, in all, and how many objects the service will hold.
#[derive(Clone, Copy, Debug)]
struct Shape { name: &'static str, objects: u8, calls: u8, events: u8, states: u8, fails: u8, quota: u16 }
const SHAPES: [Shape; 3] = [
    // Overflow, coalescing and replies, all on one object.
    Shape { name: "deep", objects: 1, calls: 2, events: 3, states: 2, fails: 1, quota: 2 },
    // Races between objects.
    Shape { name: "wide", objects: 2, calls: 1, events: 1, states: 1, fails: 1, quota: 2 },
    // A service that refuses what a client was free to create.
    Shape { name: "quota", objects: 2, calls: 1, events: 1, states: 0, fails: 0, quota: 1 },
];
/// Everything at once. Only by name, and it needs a bigger budget than the default.
const FULL: Shape = Shape { name: "full", objects: 2, calls: 2, events: 3, states: 2, fails: 1, quota: 2 };
const CREATE: u16 = 1;
const PING: u16 = 2;
const EVENT: u16 = 3;
const STATE: u16 = 4;

#[derive(Clone, PartialEq, Eq, Hash, Debug, Default)]
struct Fifo {
    /// Pushed during this step.
    out: VecDeque<Cell>,
    /// What's in the ring that comes this way.
    inn: VecDeque<Cell>,
    /// What's in the ring that goes the other way. It's CAP cells in all, so a
    /// peer that stops reading stops this side writing. There's no stage in
    /// between: a cell is in the ring or it isn't, and a late reader is a poll
    /// that hasn't happened. Reordering inside a ring is `check-link`'s subject.
    held: usize,
}
impl Cells for Fifo {
    fn capacity(&self) -> u32 { CAP as u32 }
    fn room(&mut self) -> Result<u32, Violation> { Ok((CAP - self.out.len() - self.held) as u32) }
    fn push(&mut self, c: Cell) -> Result<(), Violation> { self.out.push_back(c); Ok(()) }
    fn pop(&mut self) -> Result<Option<Cell>, Violation> { Ok(self.inn.pop_front()) }
}

/// One of the client's objects, as the world knows it.
#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug, Default)]
struct Obj {
    id: u64,
    /// The client destroyed it, or was told it failed.
    gone: bool,
    known_failed: bool,
    /// The service has adopted it, and hasn't failed it.
    served: bool,
    failed: bool,
    sent: u8, got: u8,
    state_sent: u8, state_got: u8,
}

#[derive(Clone, PartialEq, Eq, Hash, Debug, Default)]
struct Env {
    objs: [Obj; 2],
    made: u8,
    ids: u64,
    calls_made: u8,
    outstanding: Option<u64>,
    events: u8,
    states: u8,
    fails: u8,
    reset: bool,
    bad: Option<&'static str>,
}

#[derive(Clone, Debug)]
struct Sys { c: Session<Fifo>, s: Session<Fifo>, e: Env }

/// What a state is, as bytes: two systems with the same key have the same future.
struct Bytes(Vec<u8>);
impl Hasher for Bytes {
    fn write(&mut self, b: &[u8]) { self.0.extend_from_slice(b) }
    fn finish(&self) -> u64 { 0 }
}
fn key(s: &Sys) -> Box<[u8]> {
    let mut b = Bytes(Vec::with_capacity(1024));
    s.c.canon(&mut b);
    s.s.canon(&mut b);
    s.e.hash(&mut b);
    b.0.into_boxed_slice()
}

#[derive(Clone, Copy, Debug)]
enum Act { Create, Ping(usize), Destroy(usize), Event(usize), State(usize), Fail(usize), FlushC, FlushS, PollC, PollS }

fn actions() -> Vec<Act> {
    let mut v = vec![Act::Create, Act::FlushC, Act::FlushS, Act::PollC, Act::PollS];
    for o in 0..2 { v.extend([Act::Ping(o), Act::Destroy(o), Act::Event(o), Act::State(o), Act::Fail(o)]) }
    v
}

/// How often `refuse` ran: a shape that's for it has to reach it.
static REFUSED: AtomicUsize = AtomicUsize::new(0);

fn violated(e: &mut Env, x: Error) { if let Error::Closed(_) = x { e.bad.get_or_insert("a benign race closed the session"); } }

fn poll_c(s: &mut Sys) -> bool {
    let e = &mut s.e;
    match s.c.next() {
        Err(x) => { violated(e, x); false }
        Ok(None) => false,
        Ok(Some(ev)) => {
            match ev {
                Event::Request { object, opcode, body, .. } => {
                    let Some(o) = e.objs.iter_mut().find(|o| o.id == object) else { e.bad.get_or_insert("an event for no object"); return true };
                    if o.gone { e.bad.get_or_insert("an event reached a destroyed object"); }
                    let seq = body[0];
                    if opcode == EVENT {
                        if seq <= o.got { e.bad.get_or_insert("events out of order, or twice"); }
                        o.got = seq;
                    } else {
                        o.state_got = seq;
                    }
                }
                Event::Reply { call, .. } => {
                    if e.outstanding != Some(call) { e.bad.get_or_insert("a reply to a call that wasn't made"); }
                    e.outstanding = None;
                }
                Event::Failed { object, .. } => { if let Some(o) = e.objs.iter_mut().find(|o| o.id == object) { o.known_failed = true } }
                Event::Reset => e.reset = true,
                _ => {}
            }
            true
        }
    }
}

fn poll_s(s: &mut Sys) -> bool {
    enum Do { Adopt(u64), Answer(u64, u64), Nothing }
    let e = &mut s.e;
    let todo = match s.s.next() {
        Err(x) => { violated(e, x); return false }
        Ok(None) => return false,
        Ok(Some(Event::Request { object, opcode, call, body, .. })) => match opcode {
            CREATE => { let mut b = [0; 8]; b.copy_from_slice(&body[..8]); Do::Adopt(u64::from_le_bytes(b)) }
            PING => {
                if let Some(o) = e.objs.iter().find(|o| o.id == object) { if o.failed { e.bad.get_or_insert("a failed object took a request"); } }
                if call == 0 { Do::Nothing } else { Do::Answer(object, call) }
            }
            _ => Do::Nothing,
        },
        Ok(Some(Event::Destroyed { object })) => {
            if let Some(o) = e.objs.iter_mut().find(|o| o.id == object) { o.served = false }
            Do::Nothing
        }
        Ok(Some(_)) => Do::Nothing,
    };
    match todo {
        Do::Adopt(id) => match s.s.adopt(id) {
            Ok(()) => { if let Some(o) = s.e.objs.iter_mut().find(|o| o.id == id) { o.served = true } }
            Err(Error::Quota) => {
                REFUSED.fetch_add(1, Relaxed);
                if let Err(x) = s.s.refuse(id, 9) { violated(&mut s.e, x) }
            }
            Err(x) => violated(&mut s.e, x),
        },
        Do::Answer(object, call) => { if let Err(x) = s.s.reply(object, call, STATUS_OK, &[], &[]) { violated(&mut s.e, x) } }
        Do::Nothing => {}
    }
    true
}

/// Puts what was pushed into the rings, and tells each side how full the
/// ring it writes is. Returns whether a cell moved.
fn sync(s: &mut Sys) -> bool {
    let mut moved = false;
    while s.s.ring().inn.len() < CAP {
        let Some(c) = s.c.ring().out.pop_front() else { break };
        s.s.ring().inn.push_back(c);
        moved = true;
    }
    while s.c.ring().inn.len() < CAP {
        let Some(c) = s.s.ring().out.pop_front() else { break };
        s.c.ring().inn.push_back(c);
        moved = true;
    }
    s.c.ring().held = s.s.ring().inn.len();
    s.s.ring().held = s.c.ring().inn.len();
    moved
}

fn step(mut s: Sys, a: Act, b: &Shape) -> Option<Sys> {
    match a {
        Act::Create => {
            if s.e.made == b.objects { return None }
            match s.c.create(0, CREATE, &[], &[]) {
                Ok(id) => {
                    if s.e.ids & (1 << id) != 0 { s.e.bad.get_or_insert("an ID was used twice"); }
                    s.e.ids |= 1 << id;
                    let n = s.e.made as usize;
                    s.e.objs[n] = Obj { id, ..Default::default() };
                    s.e.made += 1;
                }
                Err(x) => { violated(&mut s.e, x); return None }
            }
        }
        Act::Ping(o) => {
            let x = s.e.objs[o];
            if x.id == 0 || s.e.calls_made == b.calls || s.e.outstanding.is_some() { return None }
            match s.c.call(x.id, PING, &[], &[]) {
                Ok(c) => {
                    if x.known_failed { s.e.bad.get_or_insert("a request went to an object known to have failed"); }
                    s.e.outstanding = Some(c);
                    s.e.calls_made += 1;
                }
                Err(x) => { violated(&mut s.e, x); return None }
            }
        }
        Act::Destroy(o) => {
            let x = s.e.objs[o];
            if x.id == 0 || x.gone { return None }
            match s.c.destroy(x.id) {
                Ok(()) => s.e.objs[o].gone = true,
                Err(x) => { violated(&mut s.e, x); return None }
            }
        }
        Act::Event(o) => {
            let x = s.e.objs[o];
            if !x.served || s.e.events == b.events { return None }
            match s.s.send(x.id, EVENT, &[], &[x.sent + 1]) {
                Ok(()) => { s.e.objs[o].sent += 1; s.e.events += 1 }
                Err(x) => { violated(&mut s.e, x); return None }
            }
        }
        Act::State(o) => {
            let x = s.e.objs[o];
            if !x.served || s.e.states == b.states { return None }
            match s.s.state(x.id, STATE, 0, &[x.state_sent + 1]) {
                Ok(()) => { s.e.objs[o].state_sent += 1; s.e.states += 1 }
                Err(x) => { violated(&mut s.e, x); return None }
            }
        }
        Act::Fail(o) => {
            let x = s.e.objs[o];
            if !x.served || x.failed || s.e.fails == b.fails { return None }
            match s.s.fail(x.id, 7) {
                Ok(()) => { s.e.objs[o].failed = true; s.e.fails += 1 }
                Err(x) => { violated(&mut s.e, x); return None }
            }
        }
        Act::FlushC => { if let Err(x) = s.c.flush() { violated(&mut s.e, x) } }
        Act::FlushS => { if let Err(x) = s.s.flush() { violated(&mut s.e, x) } }
        Act::PollC => { poll_c(&mut s); }
        Act::PollS => { poll_s(&mut s); }
    }
    sync(&mut s);
    let (r, k) = s.s.depth();
    if r > LIMITS.reliable || k > LIMITS.coalesced { s.e.bad.get_or_insert("a queue outgrew its limit"); }
    Some(s)
}

/// Let both sides read and write until nothing more happens, on a copy.
/// What's promised has to be true by then.
fn settle(mut s: Sys) -> Result<(), &'static str> {
    for _ in 0..64 {
        let mut moved = false;
        if s.c.flush().is_err() || s.s.flush().is_err() { return Err("a benign race closed the session") }
        moved |= sync(&mut s);
        while poll_s(&mut s) { moved = true }
        while poll_c(&mut s) { moved = true }
        moved |= sync(&mut s);
        if let Some(b) = s.e.bad { return Err(b) }
        if !moved && !s.c.backlog() && !s.s.backlog() { break }
    }
    if s.c.backlog() || s.s.backlog() { return Err("a queue never drained") }
    if s.e.outstanding.is_some() { return Err("a call was never answered") }
    for o in &s.e.objs {
        if o.id == 0 || o.gone { continue }
        if o.got < o.sent && !s.e.reset { return Err("events were lost, and nobody was told") }
        if o.state_got != o.state_sent { return Err("the latest State never arrived") }
    }
    Ok(())
}

/// A run that needs more than this stops and says so. It's a checker's limit,
/// not a machine's: an unmerged state space once took 42 GB, and the kernel
/// killed it before it had reported anything. `BUDGET_MB` overrides it.
const BUDGET_MB: usize = 4_000;
/// States kept whole for the audit.
const AUDITED: usize = 200_000;

struct Outcome { states: usize, merged: usize, bad: Option<(&'static str, Vec<Act>)>, finished: bool }

/// Two states with one key must be one state: the same verdict now, and the
/// same keys after every action. That holds from there on by induction, so
/// this tests what `canon` claims rather than trusting it.
fn same_future(a: &Sys, b: &Sys, acts: &[Act], shape: &Shape) -> bool {
    settle(a.clone()) == settle(b.clone())
        && acts.iter().all(|&x| step(a.clone(), x, shape).map(|n| key(&n)) == step(b.clone(), x, shape).map(|n| key(&n)))
}

fn explore(flaw: Flaw, shape: &Shape, budget: usize, audit: bool) -> Outcome {
    let side = |d, l| { let mut s = Session::new(d, l, Fifo::default()).unwrap(); s.flaw = flaw; s };
    let start = Sys { c: side(Side::Client, LIMITS), s: side(Side::Service, Limits { objects: shape.quota, ..LIMITS }), e: Env::default() };
    let acts = actions();
    let mut seen: HashSet<Box<[u8]>> = HashSet::from([key(&start)]);
    let mut whole: HashMap<Box<[u8]>, Sys> = HashMap::new();
    // How each state was reached, as an index back into this.
    let mut tree: Vec<(u32, Option<Act>)> = vec![(0, None)];
    let mut q = VecDeque::from([(start, 0u32)]);
    let trace = |tree: &[(u32, Option<Act>)], mut at: u32| {
        let mut t = vec![];
        while let (p, Some(a)) = tree[at as usize] { t.push(a); at = p }
        t.reverse();
        t
    };
    let (mut progress, mut merged) = (0, 0);
    while let Some((s, at)) = q.pop_front() {
        if seen.len() / 250_000 != progress {
            progress = seen.len() / 250_000;
            let mb = rss_mb();
            eprintln!("{} seen, {} queued, {} MB", seen.len(), q.len(), mb);
            if mb > budget { return Outcome { states: seen.len(), merged, bad: None, finished: false } }
        }
        if let Err(why) = settle(s.clone()) { return Outcome { states: seen.len(), merged, bad: Some((why, trace(&tree, at))), finished: true } }
        for &a in &acts {
            let Some(n) = step(s.clone(), a, shape) else { continue };
            let k = key(&n);
            if seen.contains(&k) {
                if let Some(w) = whole.get(&k) {
                    merged += 1;
                    if !same_future(w, &n, &acts, shape) {
                        let mut t = trace(&tree, at);
                        t.push(a);
                        return Outcome { states: seen.len(), merged, bad: Some(("one key, two futures", t)), finished: true };
                    }
                }
                continue
            }
            if audit && whole.len() < AUDITED { whole.insert(k.clone(), n.clone()); }
            seen.insert(k);
            tree.push((at, Some(a)));
            let id = tree.len() as u32 - 1;
            if let Some(why) = n.e.bad { return Outcome { states: seen.len(), merged, bad: Some((why, trace(&tree, id))), finished: true } }
            q.push_back((n, id));
        }
    }
    Outcome { states: seen.len(), merged, bad: None, finished: true }
}

fn rss_mb() -> usize {
    let s = std::fs::read_to_string("/proc/self/statm").unwrap_or_default();
    s.split(' ').nth(1).and_then(|x| x.parse::<usize>().ok()).unwrap_or(0) * 4096 / 1_000_000
}

fn main() {
    use Flaw::*;
    let budget = std::env::var("BUDGET_MB").ok().and_then(|b| b.parse().ok()).unwrap_or(BUDGET_MB);
    let named = std::env::args().nth(1);
    let shapes: Vec<Shape> = match named.as_deref() {
        Option::None => SHAPES.to_vec(),
        Some("full") => vec![FULL],
        Some(n) => SHAPES.iter().filter(|s| s.name == n).copied().collect(),
    };
    let mut wrong = 0;
    // The honest protocol has to hold everywhere, and every merge has to be sound.
    let mut base = HashMap::new();
    for b in &shapes {
        REFUSED.store(0, Relaxed);
        let o = explore(None, b, budget, true);
        base.insert(b.name, o.states);
        let verdict = match (&o.bad, o.finished) {
            (_, false) => { wrong += 1; "INCOMPLETE" }
            (Option::None, true) => "holds",
            (Some(_), true) => { wrong += 1; "VIOLATED" }
        };
        println!("{:32}{:11}{:>10} states, {} merges audited, refused {} times", format!("None in {}", b.name), verdict, o.states, o.merged, REFUSED.load(Relaxed));
        if b.quota < b.objects as u16 && REFUSED.load(Relaxed) == 0 { wrong += 1; println!("    never refused anything") }
        if let Some((why, t)) = o.bad { println!("    {why}\n    {t:?}") }
    }
    if named.is_some() { std::process::exit(wrong) }
    // Every flaw has to show in some shape. CanonForgetsReset changes no
    // behaviour: only the audit can see it, and it's here to prove that it can.
    for f in [ReuseIds, DestroyedIsFatal, NoGoneAnswer, FailedAcceptsRequests, StateGrows, StateKeepsOld, NoReplySlots, NoReset, IgnoreFailed, CanonForgetsReset] {
        let mut caught = false;
        for b in &shapes {
            let o = explore(f, b, budget, f == CanonForgetsReset);
            let name = format!("{f:?} in {}", b.name);
            match o.bad {
                _ if !o.finished => { wrong += 1; println!("{name:32}INCOMPLETE") }
                Some((why, t)) => { caught = true; println!("{name:32}caught {:>8} states\n    {why}\n    {t:?}", o.states) }
                Option::None if Some(&o.states) == base.get(b.name) => println!("{name:32}unseen, same state count as the baseline"),
                Option::None => println!("{name:32}unseen, {} states", o.states),
            }
        }
        if !caught { wrong += 1; println!("{f:?} NOT CAUGHT") }
    }
    std::process::exit(wrong);
}
