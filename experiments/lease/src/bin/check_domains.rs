//! Explores every state of domains being made, spending, and being killed.
//!
//! The kernel side is the real `lease::domains`. The environment keeps its
//! own ledger of what exists and never asks the kernel: two seeded flaws in
//! the Lease checker went unseen because it did.
use lease::domains::*;
use std::collections::{BTreeMap, HashMap, VecDeque};

const TOTAL: u8 = 4;
/// How many domains the run may create. It bounds generations too.
const CREATES: usize = 4;

#[derive(Clone, Copy, PartialEq, Eq, Hash)]
struct Known { cap: Cap, parent: u8 }

#[derive(Clone, Copy, PartialEq, Eq, Hash)]
struct Env {
    /// Every capability ever handed out, stale or not.
    caps: [Option<Known>; CREATES],
    made: u8,
    // The environment's own ledger. Nothing here is ever copied from the
    // kernel, and every field changes only on what the world did.
    in_use: [bool; DOMAINS],
    parent: [u8; DOMAINS],
    /// Killed, or descended from something killed.
    doomed: [bool; DOMAINS],
    objects: [u8; DOMAINS],
    pins_out: u8,
    bad: Option<&'static str>,
}

#[derive(Clone, Copy, PartialEq, Eq, Hash)]
struct Sys { k: Table, e: Env }

#[derive(Clone, Copy, Debug)]
enum Act { Create(u8, u8), Alloc(u8), Free(u8), Pin(u8, usize), Unpin(usize), Kill(usize, u8), Advance }

fn actions() -> Vec<Act> {
    let mut v = vec![Act::Advance];
    for d in 0..DOMAINS as u8 {
        v.extend([Act::Alloc(d), Act::Free(d), Act::Create(d, 1), Act::Create(d, 2)]);
        for p in 0..PINS { v.push(Act::Pin(d, p)) }
        for c in 0..CREATES { v.push(Act::Kill(c, d)) }
    }
    for p in 0..PINS { v.push(Act::Unpin(p)) }
    v
}

fn step(mut s: Sys, a: Act) -> Option<Sys> {
    let before = s;
    match a {
        Act::Create(p, g) => {
            if s.e.made as usize == CREATES { return None }
            let cap = s.k.create(p, g).ok()?;
            s.e.caps[s.e.made as usize] = Some(Known { cap, parent: p });
            s.e.made += 1;
            let c = cap.slot as usize;
            if s.e.doomed[p as usize] { s.e.bad.get_or_insert("a dying domain made a child"); }
            if s.e.in_use[c] && !s.e.doomed[c] { s.e.bad.get_or_insert("a live domain's slot was reused"); }
            s.e.in_use[c] = true;
            s.e.parent[c] = p;
            s.e.doomed[c] = false;
            s.e.objects[c] = 0;
        }
        Act::Alloc(d) => {
            s.k.alloc(d).ok()?;
            s.e.objects[d as usize] += 1;
            if s.e.doomed[d as usize] { s.e.bad.get_or_insert("a dying domain made an object"); }
        }
        Act::Free(d) => { s.k.free(d).ok()?; s.e.objects[d as usize] -= 1; }
        Act::Pin(d, p) => { s.k.pin(d, p).ok()?; s.e.objects[d as usize] -= 1; s.e.pins_out += 1; }
        Act::Unpin(p) => {
            // A Master stops when it stops. Only a pin the world knows of can.
            if s.e.pins_out == 0 { return None }
            s.k.unpin(p).ok()?;
            s.e.pins_out -= 1;
        }
        Act::Kill(c, by) => {
            let known = s.e.caps[c]?;
            // Capabilities can be handed on, so anyone might try one. Only
            // the parent's should work, and only on the domain it was made for.
            let target = known.cap.slot as usize;
            let current = s.k.domains[target].generation == known.cap.generation;
            s.k.kill(known.cap, by).ok()?;
            if !current { s.e.bad.get_or_insert("a stale capability killed the slot's new occupant"); }
            if by != known.parent { s.e.bad.get_or_insert("someone other than the parent killed a domain"); }
            doom(&mut s.e, target);
        }
        Act::Advance => { if !s.k.advance() { return None } }
    }
    check(&mut s);
    if s == before { None } else { Some(s) }
}

/// Marks a domain and all it descends to, by the environment's own tree.
fn doom(e: &mut Env, d: usize) {
    e.doomed[d] = true;
    for c in 1..DOMAINS {
        if e.in_use[c] && !e.doomed[c] && e.parent[c] as usize == d { doom(e, c) }
    }
}

/// Lets the kernel finish what it has started, then compares it with the
/// world. Done on a copy: mid-teardown, the world can't know how far it got.
fn check(s: &mut Sys) {
    let mut k = s.k;
    let mut units = 0;
    while k.advance() {
        units += 1;
        if units > 64 { s.e.bad.get_or_insert("teardown didn't finish"); return }
    }
    for d in 1..DOMAINS {
        let free = k.domains[d].life == Life::Free;
        if s.e.in_use[d] && s.e.doomed[d] && !free { s.e.bad.get_or_insert("a killed domain, or its child, kept running"); }
        if s.e.in_use[d] && !s.e.doomed[d] && free { s.e.bad.get_or_insert("a domain nobody killed is gone"); }
    }
    let budgets: u16 = k.domains.iter().filter(|d| d.life != Life::Free).map(|d| d.budget as u16).sum();
    let live: u16 = (0..DOMAINS).filter(|&d| !s.e.doomed[d]).map(|d| s.e.objects[d] as u16).sum();
    let out = live + s.e.pins_out as u16;
    if budgets + out > TOTAL as u16 { s.e.bad.get_or_insert("more units exist than the machine has"); }
    if budgets + out < TOTAL as u16 { s.e.bad.get_or_insert("units have been lost"); }
    // Every charge rests on a domain that exists.
    for p in k.pins.iter().flatten() {
        if k.domains[*p as usize].life == Life::Free { s.e.bad.get_or_insert("a pin is charged to nobody"); }
    }
    if k.pins.iter().flatten().count() != s.e.pins_out as usize {
        s.e.bad.get_or_insert("the kernel's pins don't match the Masters still running");
    }
}

/// With every Master stopped and only the kernel working, does all of it end?
fn teardown(mut s: Sys) -> Result<u32, &'static str> {
    let mut units = 0;
    for d in 1..DOMAINS {
        if s.k.domains[d].life == Life::Alive { s.k.domains[d].life = Life::Dying }
    }
    while s.k.advance() {
        units += 1;
        if units > 64 { return Err("teardown didn't finish") }
    }
    if s.k.domains.iter().skip(1).any(|d| d.life != Life::Free) { return Err("a domain never finished dying") }
    // Pins left are the root's charge now: stop the Masters and count.
    for p in 0..PINS { let _ = s.k.unpin(p); }
    if s.k.domains[ROOT as usize].budget + s.k.domains[ROOT as usize].objects != TOTAL {
        return Err("killing everything didn't give everything back");
    }
    Ok(units)
}

struct Outcome { states: usize, worst: u32, fired: BTreeMap<String, u64>, bad: Option<(&'static str, Vec<Act>)> }

fn explore(flaw: Flaw) -> Outcome {
    let start = Sys {
        k: Table::new(TOTAL, flaw),
        e: Env { caps: [None; CREATES], made: 0, in_use: [true, false, false, false], parent: [0; DOMAINS], doomed: [false; DOMAINS],
                 objects: [0; DOMAINS], pins_out: 0, bad: None },
    };
    let acts = actions();
    let mut seen: HashMap<Sys, Option<(Sys, Act)>> = HashMap::from([(start, None)]);
    let mut q = VecDeque::from([start]);
    let (mut worst, mut fired) = (0, BTreeMap::new());
    let trace = |seen: &HashMap<Sys, Option<(Sys, Act)>>, mut s: Sys| {
        let mut t = vec![];
        while let Some(Some((p, a))) = seen.get(&s) { t.push(*a); s = *p }
        t.reverse();
        t
    };
    while let Some(s) = q.pop_front() {
        match teardown(s) {
            Ok(n) => worst = worst.max(n),
            Err(why) => return Outcome { states: seen.len(), worst, fired, bad: Some((why, trace(&seen, s))) },
        }
        for &a in &acts {
            let Some(n) = step(s, a) else { continue };
            let name = format!("{a:?}");
            *fired.entry(name.split('(').next().unwrap().to_string()).or_insert(0) += 1;
            if seen.contains_key(&n) { continue }
            seen.insert(n, Some((s, a)));
            if let Some(why) = n.e.bad { return Outcome { states: seen.len(), worst, fired, bad: Some((why, trace(&seen, n))) } }
            q.push_back(n);
        }
    }
    Outcome { states: seen.len(), worst, fired, bad: None }
}

fn main() {
    use Flaw::*;
    let mut wrong = 0;
    for f in [None, FreeChild, KillSkipsChildren, RefundPinAtDeath, ChargeDiesWithDomain, CreateWhileDying, NoGeneration, UnpinKeepsCharge, AnyoneKills] {
        let o = explore(f);
        let verdict = match (&o.bad, f == None) {
            (Option::None, true) => "holds",
            (Some(_), false) => "caught",
            (Option::None, false) => { wrong += 1; "NOT CAUGHT" }
            (Some(_), true) => { wrong += 1; "VIOLATED" }
        };
        println!("{:22}{:11}{:>10} states  worst teardown {} units", format!("{f:?}"), verdict, o.states, o.worst);
        if f == None { println!("    fired: {:?}", o.fired.keys().collect::<Vec<_>>()) }
        if let Some((why, t)) = o.bad { println!("    {why}\n    {t:?}"); }
    }
    std::process::exit(wrong);
}
