//! Explores every state of calls that carry capabilities, racing with death,
//! full tables and the one wait.
//!
//! The kernel side is the real `lease::ipc`. The environment keeps its own
//! ledger, changed only by what the world did: what was closed, what died,
//! what was raised. Where a property needs to know what exists it counts the
//! slots themselves, never the kernel's counters.
use lease::ipc::*;
use std::collections::{BTreeMap, HashMap, VecDeque};

const TOKENS: usize = 2;
const RESPAWNS: u8 = 2;
const CLIENTS: [usize; 2] = [0, 2];

#[derive(Clone, Copy, PartialEq, Eq, Hash)]
struct Env {
    /// A token closed, or held by something that died.
    gone: [bool; TOKENS],
    /// A call is out, as the world knows from having made it.
    calling: [bool; DOMAINS],
    /// A token was given in a call not yet received.
    out: [Option<u8>; DOMAINS],
    bound: [bool; MEMBERS],
    owed: [bool; MEMBERS],
    /// The moment no client capability is left has passed.
    none_left: bool,
    respawns: u8,
    bad: Option<&'static str>,
}

#[derive(Clone, Copy, PartialEq, Eq, Hash)]
struct Sys { k: Kernel, e: Env }

#[derive(Clone, Copy, Debug)]
enum Act {
    Call(usize, Option<usize>), Returned(usize), Close(usize, usize), Die(usize), Respawn(usize), Raise(usize),
    Recv, Reply(Option<usize>), DropReply, Watch(usize), Unwatch(usize), Wait, Resume, Timeout,
}

fn actions() -> Vec<Act> {
    let mut v = vec![Act::Recv, Act::Reply(None), Act::DropReply, Act::Die(SERVER), Act::Wait, Act::Resume, Act::Timeout];
    for s in 0..SLOTS { v.extend([Act::Reply(Some(s)), Act::Close(SERVER, s)]) }
    for m in 0..MEMBERS { v.extend([Act::Watch(m), Act::Unwatch(m)]) }
    for c in CLIENTS {
        v.extend([Act::Call(c, None), Act::Returned(c), Act::Die(c), Act::Respawn(c), Act::Raise(c)]);
        for s in 0..SLOTS { v.extend([Act::Call(c, Some(s)), Act::Close(c, s)]) }
    }
    v
}

fn token_at(k: &Kernel, d: usize, s: usize) -> Option<u8> {
    match k.domains[d].slots[s]?.held { Held::Token(t) => Some(t), Held::Client => None }
}

fn delivered(e: &mut Env, key: u8) {
    let m = key as usize;
    if !e.bound[m] { e.bad.get_or_insert("a removed member's key was delivered"); return }
    if !e.owed[m] { e.bad.get_or_insert("a key was delivered with nothing to report"); }
    e.owed[m] = false;
}

fn step(mut s: Sys, a: Act) -> Option<Sys> {
    let before = s;
    match a {
        Act::Call(c, g) => {
            let tok = g.and_then(|g| token_at(&s.k, c, g));
            s.k.call(c, g).ok()?;
            s.e.calling[c] = true;
            s.e.out[c] = tok;
        }
        Act::Returned(c) => { s.k.returned(c).ok()?; s.e.calling[c] = false; s.e.out[c] = None; }
        Act::Close(d, slot) => {
            let tok = token_at(&s.k, d, slot);
            s.k.close(d, slot).ok()?;
            if let Some(t) = tok { s.e.gone[t as usize] = true }
        }
        Act::Die(d) => {
            if !s.k.domains[d].alive { return None }
            for slot in 0..SLOTS { if let Some(t) = token_at(&s.k, d, slot) { s.e.gone[t as usize] = true } }
            if let Some(t) = s.e.out[d] { s.e.gone[t as usize] = true }
            s.k.die(d);
            s.e.calling[d] = false;
            s.e.out[d] = None;
            if d == SERVER {
                // Whatever it was holding, every call is over now.
                s.e.out = [None; DOMAINS];
                s.e.bound = [false; MEMBERS];
                s.e.owed = [false; MEMBERS];
            }
        }
        Act::Respawn(d) => {
            if s.e.respawns == RESPAWNS { return None }
            s.k.respawn(d).ok()?;
            s.e.respawns += 1;
            s.e.calling[d] = false;
        }
        Act::Raise(c) => {
            if !s.k.domains[c].alive { return None }
            s.k.raise();
            if s.e.bound[0] { s.e.owed[0] = true }
        }
        Act::Recv => { let c = s.k.recv().ok()? as usize; s.e.out[c] = None; }
        Act::Reply(g) => {
            let tok = g.and_then(|g| token_at(&s.k, SERVER, g));
            match s.k.reply(g) {
                Ok(()) | Err(No::Stale) => {}
                Err(_) => return None,
            }
            let _ = tok;
        }
        Act::DropReply => { s.k.drop_reply().ok()?; }
        Act::Watch(m) => {
            let source = if m == 0 { Source::Signal } else { Source::NoSenders };
            s.k.watch(m, m as u8, source).ok()?;
            s.e.bound[m] = true;
            if m == 1 && s.e.none_left { s.e.owed[1] = true }
        }
        Act::Unwatch(m) => { s.k.unwatch(m).ok()?; s.e.bound[m] = false; s.e.owed[m] = false; }
        Act::Wait => { if let Some(k) = s.k.wait().ok()? { delivered(&mut s.e, k) } }
        Act::Resume => { if let Some(k) = s.k.resume().ok()? { delivered(&mut s.e, k) } }
        Act::Timeout => { s.k.timeout().ok()?; }
    }
    check(&mut s);
    if s == before { None } else { Some(s) }
}

fn check(s: &mut Sys) {
    let (k, e) = (&s.k, &mut s.e);
    // Every capability is in exactly one place, until the world destroyed it.
    let count = |t: u8| k.domains.iter().flat_map(|d| d.slots.iter().flatten())
        .filter(|x| x.held == Held::Token(t)).count();
    for t in 0..TOKENS {
        let n = count(t as u8);
        let in_transit = e.out.iter().any(|o| *o == Some(t as u8));
        if n > 1 { e.bad.get_or_insert("a capability exists twice"); }
        if n == 0 && !e.gone[t] && !in_transit { e.bad.get_or_insert("a capability was lost"); }
        if n == 1 && e.gone[t] { e.bad.get_or_insert("a destroyed capability still exists"); }
    }
    // No caller waits on nobody.
    for c in CLIENTS {
        let d = k.domains[c];
        if d.thread == Thread::Calling {
            let queued = k.calls[c].is_some();
            let active = k.active.is_some_and(|m| m.from as usize == c && m.generation == d.generation);
            if !k.domains[SERVER].alive || !(queued || active) { e.bad.get_or_insert("a caller is blocked with nobody to answer it"); }
        }
        if matches!(d.thread, Thread::Answered { .. }) && !e.calling[c] { e.bad.get_or_insert("an answer reached a thread that didn't call"); }
    }
    // The notice fires exactly when the last client capability has gone.
    let clients = k.domains.iter().flat_map(|d| d.slots.iter().flatten()).filter(|x| x.held == Held::Client).count()
        + (k.limbo == Some(Held::Client)) as usize;
    if clients == 0 && !e.none_left {
        e.none_left = true;
        if e.bound[1] { e.owed[1] = true }
    }
    if k.noticed && clients > 0 { e.bad.get_or_insert("no-senders fired with a sender alive"); }
    if clients == 0 && !k.noticed { e.bad.get_or_insert("every sender has gone and nobody was told"); }
    // The one wait.
    if k.ready.iter().flatten().count() > MEMBERS { e.bad.get_or_insert("the ready queue outgrew its members"); }
    if k.domains[SERVER].alive && k.domains[SERVER].thread == Thread::Parked && e.owed.iter().any(|o| *o) {
        e.bad.get_or_insert("a waiter sleeps through something ready");
    }
}

struct Outcome { states: usize, fired: BTreeMap<String, u64>, bad: Option<(&'static str, Vec<Act>)> }

fn explore(flaw: Flaw) -> Outcome {
    let mut k = Kernel::new(flaw);
    k.place(0, 0, Held::Client);
    k.place(0, 1, Held::Token(0));
    k.place(2, 0, Held::Client);
    k.place(SERVER, 0, Held::Token(1));
    let start = Sys { k, e: Env { gone: [false; TOKENS], calling: [false; DOMAINS], out: [None; DOMAINS], bound: [false; MEMBERS],
                                  owed: [false; MEMBERS], none_left: false, respawns: 0, bad: None } };
    let acts = actions();
    let mut seen: HashMap<Sys, Option<(Sys, Act)>> = HashMap::from([(start, None)]);
    let mut q = VecDeque::from([start]);
    let mut fired = BTreeMap::new();
    while let Some(s) = q.pop_front() {
        for &a in &acts {
            let Some(n) = step(s, a) else { continue };
            let name = format!("{a:?}");
            *fired.entry(name.split('(').next().unwrap().to_string()).or_insert(0) += 1;
            if seen.contains_key(&n) { continue }
            seen.insert(n, Some((s, a)));
            if let Some(why) = n.e.bad {
                let (mut t, mut at) = (vec![], n);
                while let Some(Some((p, a))) = seen.get(&at) { t.push(*a); at = *p }
                t.reverse();
                return Outcome { states: seen.len(), fired, bad: Some((why, t)) };
            }
            q.push_back(n);
        }
    }
    Outcome { states: seen.len(), fired, bad: None }
}

fn main() {
    use Flaw::*;
    let mut wrong = 0;
    let mut base = 0;
    for f in [None, GiftTakenAtCall, GiftCopied, DeathLeavesCallers, DroppedReplyLeavesCaller, ReplyNoGeneration, NoReserve,
              FullTableDropsGift, NoWakeOnRaise, QueuedStaysSet, NoCoalesce, RemoveLeavesQueued,
              InFlightNotCounted, DeathKeepsSenders, WatchMissesPast] {
        let o = explore(f);
        if f == None { base = o.states }
        let verdict = match (&o.bad, f == None) {
            (Option::None, true) => "holds",
            (Some(_), false) => "caught",
            (Option::None, false) => { wrong += 1; "NOT CAUGHT" }
            (Some(_), true) => { wrong += 1; "VIOLATED" }
        };
        println!("{:26}{:11}{:>10} states", format!("{f:?}"), verdict, o.states);
        if f == None { println!("    fired: {:?}", o.fired.keys().collect::<Vec<_>>()) }
        if f != None && o.bad.is_none() && o.states == base { println!("    same state count as the baseline") }
        if let Some((why, t)) = o.bad { println!("    {why}\n    {t:?}"); }
    }
    std::process::exit(wrong);
}
