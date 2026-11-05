//! Can a Link's two sides both go to sleep with work outstanding?
//!
//! Unlike the other checkers this explores a model, not the shipped code: a
//! race lives between instructions, so each step here is one load or store of
//! `qos::Link`'s `send`, `recv` and `sleep_on_*`. Stores go through a store
//! buffer, drained at any time, so a store can be seen late, which is the
//! reordering that breaks this kind of handshake. `fence` waits for the buffer
//! to drain. That is weaker than aarch64's model in other ways: see 04.
//!
//! `need` is `sleep_on_room`: the producer moves that many cells at a time, or
//! what's left, and sleeps while there's less room than that. A move here is one
//! store, where `send` publishes each cell. That only makes data later for the
//! consumer, and the consumer still frees one cell at a time.
use std::collections::{HashMap, VecDeque};

// Four, so that at `cap` 3 and `need` 2 the producer really does sleep with room
// for one cell. With three that shape never slept, and its flaws went unseen.
const N: u8 = 4;

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
enum Var { Head, Tail, WantData, WantSpace }

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
enum Flaw { None, NoFence, NoRecheck, NoRaise, RaiseBeforePublish, NoSpaceRecheck, NoSpaceRaise }

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
enum Pc { Look, Move, Fence, Check, Arm, ArmFence, Recheck, Park, Done }

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
struct Side { pc: Pc, count: u8, buf: [Option<(Var, u8)>; 2], woken: bool }

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
struct S { mem: [u8; 4], p: Side, c: Side }

fn read(s: &S, side: &Side, v: Var) -> u8 {
    for e in side.buf.iter().rev().flatten() { if e.0 == v { return e.1 } }
    s.mem[v as usize]
}
fn store(side: &mut Side, v: Var, x: u8) -> bool {
    match side.buf.iter().position(|e| e.is_none()) { Some(i) => { side.buf[i] = Some((v, x)); true } None => false }
}
fn flush(mem: &mut [u8; 4], side: &mut Side) -> bool {
    let Some((v, x)) = side.buf[0] else { return false };
    mem[v as usize] = x;
    side.buf[0] = side.buf[1];
    side.buf[1] = None;
    true
}

/// One step of one side. `me` is what it counts, `peer` what it reads, and
/// `want_in` the flag it sets and `want_out` the flag it checks.
fn run(s: S, is_p: bool, f: Flaw, cap: u8, need: u8) -> Option<S> {
    let mut n = s;
    let (me, want_mine, want_theirs, mine, theirs) = if is_p {
        (&mut n.p, Var::WantSpace, Var::WantData, Var::Head, Var::Tail)
    } else {
        (&mut n.c, Var::WantData, Var::WantSpace, Var::Tail, Var::Head)
    };
    let can_move = |peer: u8, count: u8| if is_p { count.wrapping_sub(peer) + need.min(N - count) <= cap } else { peer.wrapping_sub(count) > 0 };
    let (no_fence, no_recheck, no_raise) = if is_p {
        (f == Flaw::NoFence, f == Flaw::NoSpaceRecheck, f == Flaw::NoRaise)
    } else {
        (f == Flaw::NoFence, f == Flaw::NoRecheck, f == Flaw::NoSpaceRaise)
    };
    let early_raise = is_p && f == Flaw::RaiseBeforePublish;
    let mut raise = false;
    match me.pc {
        Pc::Done => return None,
        Pc::Look => {
            let peer = read(&s, &*me, theirs);
            if me.count == N { me.pc = Pc::Done }
            else if can_move(peer, me.count) { me.pc = if early_raise { Pc::Check } else { Pc::Move } }
            else { me.pc = Pc::Arm }
        }
        Pc::Move => {
            let c = if is_p { (me.count + need).min(N) } else { me.count + 1 };
            if !store(me, mine, c) { return None }
            me.count = c;
            me.pc = if early_raise { Pc::Look } else { Pc::Fence };
        }
        Pc::Fence => {
            if !no_fence && me.buf[0].is_some() { return None }
            me.pc = Pc::Check;
        }
        Pc::Check => {
            if read(&s, &*me, want_theirs) != 0 && !no_raise { raise = true }
            me.pc = if early_raise { Pc::Move } else { Pc::Look };
        }
        Pc::Arm => {
            if !store(me, want_mine, 1) { return None }
            me.pc = Pc::ArmFence;
        }
        Pc::ArmFence => {
            if !no_fence && me.buf[0].is_some() { return None }
            me.pc = Pc::Recheck;
        }
        Pc::Recheck => {
            let peer = read(&s, &*me, theirs);
            if !no_recheck && can_move(peer, me.count) {
                if !store(me, want_mine, 0) { return None }
                me.pc = Pc::Look;
            } else { me.pc = Pc::Park }
        }
        Pc::Park => {
            if !me.woken { return None }
            if !store(me, want_mine, 0) { return None }
            me.woken = false;
            me.pc = Pc::Look;
        }
    }
    if raise { if is_p { n.c.woken = true } else { n.p.woken = true } }
    Some(n)
}

fn successors(s: S, f: Flaw, cap: u8, need: u8) -> Vec<S> {
    let mut v = vec![];
    v.extend(run(s, true, f, cap, need));
    v.extend(run(s, false, f, cap, need));
    let mut a = s; if flush(&mut a.mem, &mut a.p) { v.push(a) }
    let mut b = s; if flush(&mut b.mem, &mut b.c) { v.push(b) }
    v
}

fn explore(f: Flaw, cap: u8, need: u8) -> (usize, Option<S>) {
    let side = Side { pc: Pc::Look, count: 0, buf: [None; 2], woken: false };
    let start = S { mem: [0; 4], p: side, c: side };
    let mut seen: HashMap<S, ()> = HashMap::from([(start, ())]);
    let mut q = VecDeque::from([start]);
    while let Some(s) = q.pop_front() {
        let next = successors(s, f, cap, need);
        // Stuck with work left is the failure: both asleep, or one asleep
        // and the other finished, with nothing that will ever wake it.
        if next.is_empty() && !(s.p.pc == Pc::Done && s.c.pc == Pc::Done) { return (seen.len(), Some(s)) }
        if s.c.count > s.p.count { return (seen.len(), Some(s)) }
        for n in next { if seen.insert(n, ()).is_none() { q.push_back(n) } }
    }
    (seen.len(), None)
}

fn main() {
    use Flaw::*;
    let mut wrong = 0;
    for (cap, need) in [(1u8, 1u8), (2, 1), (2, 2), (3, 2)] {
        let mut base = 0;
        for f in [None, NoFence, NoRecheck, NoRaise, RaiseBeforePublish, NoSpaceRecheck, NoSpaceRaise] {
            let (states, bad) = explore(f, cap, need);
            if f == None { base = states }
            let verdict = match (&bad, f == None) {
                (Option::None, true) => "holds",
                (Some(_), false) => "caught",
                (Option::None, false) => { wrong += 1; "NOT CAUGHT" }
                (Some(_), true) => { wrong += 1; "VIOLATED" }
            };
            println!("cap {cap} need {need} {:20}{:11}{:>9} states", format!("{f:?}"), verdict, states);
            if f != None && bad.is_none() && states == base { println!("    same state count as the baseline") }
            if let Some(s) = bad { println!("    stuck: producer {:?} {}, consumer {:?} {}, memory {:?}", s.p.pc, s.p.count, s.c.pc, s.c.count, s.mem) }
        }
    }
    std::process::exit(wrong);
}
