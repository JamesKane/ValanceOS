//! Explores every state reachable by a small Sky1-shaped machine.
//!
//! The kernel side is the real `lease` crate. Everything else is an
//! adversary: holders never have to cooperate, cores keep stale translations
//! until the hardware says otherwise, a stream goes on mastering until it
//! has drained, and deadlines fire in any order.
use lease::*;
use std::collections::{BTreeMap, HashSet, VecDeque};

// Who's who. A: power service. B: clock service. D1: display. D2: AEU, or in a
// frame pool the GPU service. C: a client that holds memory and no device.
const A: Dom = Dom::Id(0);
const B: Dom = Dom::Id(1);
const D1: Dom = Dom::Id(2);
const D2: Dom = Dom::Id(3);
const C: Dom = Dom::Id(4);
const DOMS: [Dom; 5] = [A, B, D1, D2, C];
fn di(d: Dom) -> usize { match d { Dom::Id(i) => i as usize, Dom::Kernel => unreachable!() } }

// Supplies. SP powers the block, SC clocks it, SM powers the SMMU.
const SP: usize = 0; const SC: usize = 1; const SM: usize = 2;
const SG: usize = 3;  // a frame pool's GPU, on a supply of its own
// Leases.
const LP: L = 0;      // SP, to B, which derives the clock from it
const LC: L = 1;      // SC, under LP, to the fate group
const LM: L = 2;      // SM, held by the kernel for the SMMU
const LD: L = 3;      // D1's bundle: LC and LM
const LE: L = 4;      // D2's lease, under LC: shares D1's fate
const LX: L = 5;      // a spare slot, for a mint attempted at any time
const LR: L = 6;      // a new lease on SP after it has been cut

/// One chip's shape of the same machine.
struct Scn {
    name: &'static str,
    /// Each stream goes through a translator the kernel owns.
    confined: [bool; STREAMS],
    /// A confined stream's lease depends on an SMMU lease.
    smmu: bool,
    /// The supply the SMMU runs on.
    smmu_supply: usize,
    /// A foreign peer runs on this lease.
    peer: Option<L>,
    /// A frame pool: two Masters, a GPU on its own supply, and a client.
    pool: bool,
}
const SCENARIOS: [Scn; 7] = [
    // Display on the MMHUB SMMU, which has its own power domain.
    Scn { name: "sky1", confined: [true, true], smmu: true, smmu_supply: SM, peer: None, pool: false },
    // Adreno: the GPU SMMU is in CX, on the same supply as what it translates.
    Scn { name: "q8b-gpu", confined: [true, true], smmu: true, smmu_supply: SP, peer: None, pool: false },
    // MDSS in bypass, and a DSP that hangs the SoC if cut while running.
    Scn { name: "q8b-mdss-dsp", confined: [false, false], smmu: false, smmu_supply: SM, peer: Some(LE), pool: false },
    // Nothing but PCIe has an IOMMU mapping, and that IOMMU is disabled.
    Scn { name: "k3", confined: [false, false], smmu: false, smmu_supply: SM, peer: None, pool: false },
    // The desktop's frame pool: stream 0 is the display, stream 1 the GPU.
    // Sky1: a confined DPU and an unconfined G720.
    Scn { name: "sky1-pool", confined: [true, false], smmu: true, smmu_supply: SM, peer: None, pool: true },
    // Q8B: the reverse, a display in bypass and a GPU behind its SMMU.
    Scn { name: "q8b-pool", confined: [false, true], smmu: true, smmu_supply: SM, peer: None, pool: true },
    // K3: neither.
    Scn { name: "k3-pool", confined: [false, false], smmu: false, smmu_supply: SM, peer: None, pool: true },
];
fn supply_of(sc: &Scn, l: usize) -> Option<usize> {
    match l as L {
        LP | LR => Some(SP), LC => Some(SC), LM => Some(sc.smmu_supply),
        LE if sc.pool => Some(SG),
        _ => None,
    }
}
fn streams(sc: &Scn) -> usize { if sc.pool { 2 } else { 1 } }
/// A pool tests many Loans on one Memory, so a second Memory only multiplies
/// the states: with two, the run outgrew 27 GB unfinished.
fn mems(sc: &Scn) -> usize { if sc.pool { 1 } else { MEMS } }
/// The stream's holder, who is also the one who lends through it.
const SHOLDER: [Dom; STREAMS] = [D1, D2];
// Windows. W0: D1's. W1: D2's. W2: a mint attempted at any time. W3: on LR.
const WLEASE: [L; WINDOWS] = [LD, LE, LD, LR];
const CORES: usize = 2;

#[derive(Clone, Copy, PartialEq, Eq, Hash)]
struct Env {
    pte: [bool; WINDOWS],
    tlb: [[bool; WINDOWS]; CORES],
    stream_on: [bool; STREAMS],
    abort_posted: [bool; STREAMS],
    /// What each Master can reach.
    reach: [[bool; MEMS]; STREAMS],
    allocated: [bool; MEMS],
    /// Who really holds each Memory, one bit per domain. Kept here because the
    /// kernel's own record is what's being tested.
    held: [u8; MEMS],
    supply: [bool; 4],
    alive: [bool; 5],
    peer_stop_posted: bool,
    peer_stopped: bool,
    scn: u8,
    bad: Option<&'static str>,
}
impl Env {
    fn sc(&self) -> &'static Scn { &SCENARIOS[self.scn as usize] }
    fn smmu_touch(&mut self, s: S) {
        let sc = self.sc();
        if sc.confined[s as usize] && sc.smmu && !self.supply[sc.smmu_supply] {
            self.bad.get_or_insert("kernel touched an SMMU with no power");
        }
    }
}
impl Hal for Env {
    fn map(&mut self, w: W) { self.pte[w as usize] = true }
    fn unmap(&mut self, w: W) { self.pte[w as usize] = false }
    fn tlb_clean(&self, w: W) -> bool { (0..CORES).all(|c| !self.tlb[c][w as usize]) }
    fn stream_enable(&mut self, s: S) {
        self.smmu_touch(s);
        self.stream_on[s as usize] = true;
        self.abort_posted[s as usize] = false;
    }
    fn stream_abort(&mut self, s: S) {
        self.smmu_touch(s);
        // Nothing translates an unconfined Master, so nothing is listening.
        if self.sc().confined[s as usize] { self.abort_posted[s as usize] = true }
    }
    fn peer_stop(&mut self, _: P) { self.peer_stop_posted = true }
    fn peer_stopped(&self, _: P) -> bool { self.peer_stopped }
    fn stream_drained(&self, s: S) -> bool { !self.stream_on[s as usize] }
    fn iommu_map(&mut self, s: S, m: M) { self.smmu_touch(s); self.reach[s as usize][m as usize] = true }
    fn iommu_unmap(&mut self, s: S, m: M) {
        self.smmu_touch(s);
        // With no translator there's nothing to unmap: a device that was given
        // an address still has it.
        if self.sc().confined[s as usize] { self.reach[s as usize][m as usize] = false }
    }
    fn free(&mut self, m: M) { self.allocated[m as usize] = false }
}

#[derive(Clone, Copy, PartialEq, Eq, Hash)]
struct Sys { k: Graph, e: Env }

#[derive(Clone, Copy, Debug)]
enum Act {
    End(L), Release(L), Expire(L), Done(L), Cut(L), Die(usize), Advance,
    Load(usize, W), Tlbi(usize, W), Dma(S), Drain(S),
    MintWindow(W), MintLease, Lend(S, M), Retire(S, M), PowerOn, Regrant, MapNew,
    PeerAck, DriverUnmap(S, M), Share(M, usize), Close(M, usize), Touch(M), Restream,
}

fn window_on(w: usize, e: &Env) -> bool {
    if e.sc().pool && w == 1 { e.supply[SG] }
    else if w == 3 { e.supply[SP] }
    else { e.supply[SP] && e.supply[SC] }
}

/// Is stream `st`'s block running? A stream minted again runs on LR alone.
fn stream_block_on(st: usize, k: &Graph, e: &Env) -> bool {
    if st == 1 { e.supply[SG] }
    else if k.streams[0].lease == LR { e.supply[SP] }
    else { e.supply[SP] && e.supply[SC] }
}

fn live(k: &Graph, l: L) -> bool { !matches!(k.leases[l as usize].state, State::Clear | State::Ended) }

fn touch(s: &mut Sys, w: usize) {
    if !window_on(w, &s.e) { s.e.bad.get_or_insert("CPU touched a block with no supply"); }
    if !live(&s.k, s.k.windows[w].lease) { s.e.bad.get_or_insert("CPU used a window after its lease was clear"); }
}

fn step(mut s: Sys, a: Act) -> Option<Sys> {
    let before = s;
    match a {
        Act::End(l) => {
            let p = s.k.leases[l as usize].provider?;
            if p == Dom::Kernel || s.k.end(l, p).is_err() { return None }
        }
        Act::Release(l) => {
            let h = s.k.leases[l as usize].holder;
            if h == Dom::Kernel || !s.e.alive[di(h)] || s.k.release(l, h).is_err() { return None }
        }
        Act::Expire(l) => s.k.expire(l),
        Act::Done(l) => {
            let p = s.k.leases[l as usize].provider?;
            if !s.e.alive[di(p)] { return None }
            let e = &mut s.e;
            if s.k.provider_done(l, p, false, e).is_err() { return None }
        }
        Act::Cut(l) => {
            // The provider's rule, and the assumption the kernel rests on: a
            // supply is cut only when every lease on it is clear.
            let sup = supply_of(s.e.sc(), l as usize)?;
            if s.k.leases[l as usize].state != State::Clear { return None }
            let sc = s.e.sc();
            let mine = |i: usize| supply_of(sc, i) == Some(sup) && s.k.leases[i].state != State::Free;
            if !(0..LEASES).filter(|&i| mine(i)).all(|i| !live(&s.k, i as L)) { return None }
            let p = s.k.leases[l as usize].provider?;
            if !s.e.alive[di(p)] { return None }
            s.e.supply[sup] = false;
            if s.e.sc().peer.is_some() && !s.e.peer_stopped && peer_supply_cut(&s, sup) {
                s.e.bad.get_or_insert("a supply was cut under a running peer: the SoC hangs");
            }
            // A power cut ends any Master on it, and what it could reach,
            // whatever else was true.
            for st in 0..STREAMS {
                let power = if st == 0 { SP } else { SG };
                if sup == power && !s.e.sc().confined[st] {
                    s.e.stream_on[st] = false;
                    s.e.reach[st] = [false; MEMS];
                }
            }
            let e = &mut s.e;
            s.k.provider_done(l, p, sup == SP || sup == SG, e).ok()?;
        }
        Act::PeerAck => {
            if !s.e.peer_stop_posted || s.e.peer_stopped { return None }
            s.e.peer_stopped = true;
        }
        Act::DriverUnmap(st, m) => {
            // Trusted, by rule 9: the driver of an unconfined Master really
            // takes this memory out of its reach. Nobody can check.
            let (si, mi) = (st as usize, m as usize);
            if s.e.sc().confined[si] || !s.e.reach[si][mi] || !s.e.alive[di(SHOLDER[si])] { return None }
            s.e.reach[si][mi] = false;
        }
        Act::Die(d) => {
            if !s.e.alive[d] { return None }
            s.e.alive[d] = false;
            for h in &mut s.e.held { *h &= !(1 << d) }
            s.k.domain_died(DOMS[d]);
        }
        Act::Advance => { if !s.k.advance(&mut s.e) { return None } }
        Act::Load(c, w) => {
            let wi = w as usize;
            if s.k.windows[wi].state == Dep::None { return None }
            let holder = s.k.leases[s.k.windows[wi].lease as usize].holder;
            if holder != Dom::Kernel && !s.e.alive[di(holder)] { return None }
            if s.e.tlb[c][wi] { touch(&mut s, wi) }
            else if s.e.pte[wi] { s.e.tlb[c][wi] = true; touch(&mut s, wi) }
            else { return None } // a page fault: the outcome we want
        }
        Act::Tlbi(c, w) => {
            if s.e.pte[w as usize] || !s.e.tlb[c][w as usize] { return None }
            s.e.tlb[c][w as usize] = false;
        }
        Act::Dma(st) => {
            let si = st as usize;
            if !s.e.stream_on[si] { return None }
            // Nothing stopped an unconfined Master before the cut, so the cut
            // freezes it, mid-burst if it was busy. Whether the bus survives
            // that is a question for the board. A clock can come back, and
            // the Master with it, so this isn't a reset.
            let on = stream_block_on(si, &s.k, &s.e);
            if !s.e.sc().confined[si] && !on { return None }
            if !on { s.e.bad.get_or_insert("a Master ran with no supply"); }
            let sc = s.e.sc();
            if sc.confined[si] && sc.smmu && !s.e.supply[sc.smmu_supply] {
                s.e.bad.get_or_insert("a Master was translated by an SMMU with no power");
            }
            for m in 0..MEMS {
                if s.e.reach[si][m] && !s.e.allocated[m] { s.e.bad.get_or_insert("a Master reached freed memory"); }
            }
        }
        Act::Drain(st) => {
            let si = st as usize;
            if !s.e.abort_posted[si] || !s.e.stream_on[si] { return None }
            s.e.stream_on[si] = false;
        }
        Act::MintWindow(w) => { s.k.mint_window(w, WLEASE[w as usize], &mut s.e).ok()?; }
        Act::MintLease => { s.k.mint_lease(LX, None, D1, [Some(LD), None]).ok()?; }
        Act::Lend(st, m) => {
            let h = SHOLDER[st as usize];
            if !s.e.alive[di(h)] { return None }
            s.k.lend(st, m, h, &mut s.e).ok()?;
        }
        Act::Retire(st, m) => {
            let si = st as usize;
            if !s.e.alive[di(SHOLDER[si])] { return None }
            // An unconfined Master's driver retires only what it has really
            // taken out of reach. That is rule 9's assumption, and DriverLies
            // drops it.
            if !s.e.sc().confined[si] && s.e.reach[si][m as usize] && s.k.flaw != Flaw::DriverLies { return None }
            s.k.retire(st, m, &mut s.e).ok()?;
        }
        Act::Share(m, d) => {
            if !s.e.alive[4] || !s.e.alive[d] { return None }
            s.k.share(m, C, DOMS[d]).ok()?;
            s.e.held[m as usize] |= 1 << d;
        }
        Act::Close(m, d) => {
            if !s.e.alive[d] { return None }
            s.k.close(m, DOMS[d]).ok()?;
            s.e.held[m as usize] &= !(1 << d);
        }
        Act::Touch(m) => {
            // Whoever still holds a mapping may read it at any moment.
            if s.e.held[m as usize] == 0 { return None }
            if !s.e.allocated[m as usize] { s.e.bad.get_or_insert("a holder touched freed memory"); }
        }
        Act::Restream => {
            if s.k.leases[LR as usize].state != State::Held { return None }
            s.k.mint_stream(0, LR, &mut s.e).ok()?;
        }
        Act::PowerOn => {
            if s.e.supply[SP] || !s.e.alive[0] { return None }
            s.e.supply[SP] = true;
        }
        Act::Regrant => {
            if !s.e.supply[SP] || !s.e.alive[0] || !s.e.alive[2] { return None }
            if s.k.leases[LP as usize].state != State::Ended { return None }
            // A stream on it will need the SMMU again.
            let sc = s.e.sc();
            let smmu = (sc.pool && sc.smmu && sc.confined[0]).then_some(LM);
            s.k.mint_lease(LR, Some(A), D1, [smmu, None]).ok()?;
        }
        Act::MapNew => { s.k.mint_window(3, LR, &mut s.e).ok()?; }
    }
    // A holder is always asked before it is forced.
    for l in 0..LEASES {
        let own = matches!(a, Act::Release(x) if x as usize == l)
            || matches!(a, Act::Die(d) if s.k.leases[l].holder == DOMS[d]);
        if before.k.leases[l].state == State::Held && s.k.leases[l].state == State::Severing && !own {
            s.e.bad.get_or_insert("a holder was cut off without being asked");
        }
    }
    // A clean DMA or a TLB hit changes nothing, and still has to be tried.
    if s == before && !matches!(a, Act::Dma(_) | Act::Load(..) | Act::Touch(_)) { None } else { Some(s) }
}

/// Would cutting `sup` take the peer's power with it?
fn peer_supply_cut(s: &Sys, sup: usize) -> bool {
    let Some(pl) = s.e.sc().peer else { return false };
    let sc = s.e.sc();
    fn on(sc: &Scn, k: &Graph, l: L, sup: usize) -> bool {
        supply_of(sc, l as usize) == Some(sup)
            || k.leases[l as usize].parents.into_iter().flatten().any(|p| on(sc, k, p, sup))
    }
    on(sc, &s.k, pl, sup)
}

fn actions(sc: &Scn) -> Vec<Act> {
    let mut v = vec![Act::Advance, Act::PowerOn, Act::Regrant];
    // A pool drops what the other scenarios already cover, to stay in reach.
    if !sc.pool { v.extend([Act::MintLease, Act::MapNew]) } else { v.push(Act::Restream) }
    for st in 0..streams(sc) as S {
        if sc.confined[st as usize] { v.push(Act::Drain(st)) }
        // NO_DMA hides the shortest failure of StreamIgnoresSmmu, so that the
        // kernel's own touch of the SMMU can be seen to fail as well.
        if std::env::var_os("NO_DMA").is_none() { v.push(Act::Dma(st)) }
        for m in 0..mems(sc) as M {
            v.extend([Act::Lend(st, m), Act::Retire(st, m)]);
            if !sc.confined[st as usize] { v.push(Act::DriverUnmap(st, m)) }
        }
    }
    if sc.peer.is_some() { v.push(Act::PeerAck) }
    // Bundles have no provider, and nobody but the kernel can release LM.
    for l in 0..LEASES as L {
        if sc.pool && l == LX { continue }
        if l != LM || sc.smmu { v.push(Act::Expire(l)) }
        if l != LM { v.push(Act::Release(l)) }
        if supply_of(sc, l as usize).is_some() && (l != LM || sc.smmu) {
            v.extend([Act::End(l), Act::Done(l), Act::Cut(l)]);
        }
    }
    for d in 0..if sc.pool { 5 } else { 4 } { v.push(Act::Die(d)) }
    for w in 0..WINDOWS as W {
        if sc.pool && w >= 2 { continue }
        if w == 2 { v.push(Act::MintWindow(w)) }
        for c in 0..if sc.pool { 1 } else { CORES } { v.extend([Act::Load(c, w), Act::Tlbi(c, w)]) }
    }
    if sc.pool {
        for m in 0..mems(sc) as M {
            v.extend([Act::Touch(m), Act::Close(m, 4)]);
            for d in [2, 3] { v.extend([Act::Share(m, d), Act::Close(m, d)]) }
        }
    }
    v
}

fn initial(scn: u8, flaw: Flaw) -> Sys {
    let sc = &SCENARIOS[scn as usize];
    let mut k = Graph::new(flaw);
    let mut e = Env {
        pte: [false; WINDOWS], tlb: [[false; WINDOWS]; CORES],
        stream_on: [false; STREAMS], abort_posted: [false; STREAMS], reach: [[false; MEMS]; STREAMS],
        allocated: [true; MEMS], held: [0; MEMS], supply: [true; 4], alive: [true; 5],
        peer_stop_posted: false, peer_stopped: false, scn, bad: None,
    };
    k.mint_lease(LP, Some(A), B, [None, None]).unwrap();
    k.mint_lease(LC, Some(B), D1, [Some(LP), None]).unwrap();
    if sc.smmu { k.mint_lease(LM, Some(A), Dom::Kernel, [None, None]).unwrap(); }
    let via = |st: usize| (sc.smmu && sc.confined[st] && flaw != Flaw::StreamIgnoresSmmu).then_some(LM);
    k.mint_lease(LD, None, D1, [Some(LC), via(0)]).unwrap();
    if sc.pool { k.mint_lease(LE, Some(A), D2, [via(1), None]).unwrap(); }
    else { k.mint_lease(LE, None, D2, [Some(LC), None]).unwrap(); }
    k.mint_window(0, LD, &mut e).unwrap();
    k.mint_window(1, LE, &mut e).unwrap();
    for st in 0..STREAMS { k.unconfined[st] = !sc.confined[st]; }
    k.mint_stream(0, LD, &mut e).unwrap();
    if sc.pool { k.mint_stream(1, LE, &mut e).unwrap(); }
    if let Some(l) = sc.peer { k.attach_peer(0, l) }
    // A pool's memory starts with the client, and the others are given it.
    let first = if sc.pool { 1 << 4 } else { 1 << 2 };
    k.mems = [Mem { live: false, holders: 0, lent: 0 }; MEMS];
    e.allocated = [false; MEMS];
    for m in 0..mems(sc) {
        k.mems[m] = Mem { live: true, holders: first, lent: 0 };
        e.allocated[m] = true;
        e.held[m] = first;
    }
    Sys { k, e }
}

/// With no cooperation at all, only time and the kernel, does every ending
/// lease get clear? Returns the number of units of kernel work it took.
fn deadlines_alone(mut s: Sys) -> Result<u32, &'static str> {
    let mut units = 0;
    loop {
        let mut moved = false;
        for l in 0..LEASES as L { let b = s.k; s.k.expire(l); moved |= b != s.k; }
        for c in 0..CORES { for w in 0..WINDOWS { if !s.e.pte[w] && s.e.tlb[c][w] { s.e.tlb[c][w] = false; moved = true } } }
        for st in 0..STREAMS {
            if s.e.abort_posted[st] && s.e.stream_on[st] { s.e.stream_on[st] = false; moved = true }
        }
        if s.k.advance(&mut s.e) { moved = true; units += 1 }
        if !moved { break }
    }
    for l in s.k.leases {
        // Pinned is an answer: it means "don't cut", and it is final.
        if matches!(l.state, State::Quiescing | State::Severing | State::Clear) {
            return Err("a lease stayed stuck with nobody cooperating");
        }
    }
    // Rule 8: a dead domain's Masters stop, and its memory comes back.
    for d in s.k.windows.iter().chain(s.k.streams.iter()) {
        let h = s.k.leases[d.lease as usize].holder;
        if d.state == Dep::Live && h != Dom::Kernel && !s.e.alive[di(h)] {
            return Err("a dead domain's dependent outlived it");
        }
    }
    // A Loan on a stream that's gone can never be collected.
    for m in s.k.mems {
        for st in 0..STREAMS {
            if m.lent & 1 << st != 0 && matches!(s.k.streams[st].state, Dep::None | Dep::Gone) {
                return Err("memory stayed lent to a stream that's gone");
            }
        }
        // A live or Loose stream may keep it: that's a Loan, or a safe leak.
        if m.live && m.holders == 0 && m.lent == 0 { return Err("memory nobody holds never came back") }
    }
    Ok(units)
}

struct Outcome { states: usize, worst: u32, fired: BTreeMap<String, u64>, bad: Option<(&'static str, Vec<Act>)> }

/// Two independent 64-bit hashes. Whole states would need tens of GB, and at
/// 128 bits a collision among 10^8 states has odds near 10^-23.
fn fingerprint(s: &Sys) -> u128 {
    use std::hash::{DefaultHasher, Hash, Hasher};
    let (mut a, mut b) = (DefaultHasher::new(), DefaultHasher::new());
    0x5eed_u32.hash(&mut b);
    s.hash(&mut a);
    s.hash(&mut b);
    (a.finish() as u128) << 64 | b.finish() as u128
}

fn explore(scn: u8, flaw: Flaw) -> Outcome {
    let acts = actions(&SCENARIOS[scn as usize]);
    let start = initial(scn, flaw);
    let mut seen: HashSet<u128> = HashSet::from([fingerprint(&start)]);
    // Parent links only: a trace is rebuilt by walking back through them.
    let mut nodes: Vec<(u32, u8)> = vec![(0, 0)];
    let mut q = VecDeque::from([(start, 0u32)]);
    let mut worst = 0;
    let mut fired = BTreeMap::new();
    let trace = |nodes: &Vec<(u32, u8)>, mut i: u32| {
        let mut t = vec![];
        while i != 0 { let (p, a) = nodes[i as usize]; t.push(acts[a as usize]); i = p }
        t.reverse();
        t
    };
    while let Some((s, id)) = q.pop_front() {
        match deadlines_alone(s) {
            Ok(n) => worst = worst.max(n),
            Err(why) => return Outcome { states: seen.len(), worst, fired, bad: Some((why, trace(&nodes, id))) },
        }
        for (ai, &a) in acts.iter().enumerate() {
            let Some(n) = step(s, a) else { continue };
            *fired.entry(format!("{a:?}")).or_insert(0) += 1;
            if !seen.insert(fingerprint(&n)) { continue }
            let nid = nodes.len() as u32;
            nodes.push((id, ai as u8));
            if let Some(why) = n.e.bad {
                return Outcome { states: seen.len(), worst, fired, bad: Some((why, trace(&nodes, nid))) };
            }
            q.push_back((n, nid));
            if seen.len() % 25_000_000 == 0 {
                eprintln!("{} {flaw:?}: {} states, {} waiting", SCENARIOS[scn as usize].name, seen.len(), q.len());
            }
        }
    }
    Outcome { states: seen.len(), worst, fired, bad: None }
}

fn report(scn: u8, f: Flaw) -> bool {
    let sc = &SCENARIOS[scn as usize];
    let o = explore(scn, f);
    let clean = f == Flaw::None;
    let (verdict, good) = match (&o.bad, clean) {
        (None, true) => ("holds", true),
        (Some(_), false) => ("caught", true),
        (None, false) => ("NOT CAUGHT", false),
        (Some(_), true) => ("VIOLATED", false),
    };
    println!("{:14}{:22}{:11}{:>10} states  worst teardown {} units", sc.name, format!("{f:?}"), verdict, o.states, o.worst);
    if clean {
        // A check that never reaches an action says nothing about it.
        let all = actions(sc);
        let dead: Vec<_> = all.iter().map(|a| format!("{a:?}")).filter(|a| !o.fired.contains_key(a)).collect();
        println!("    {} of {} actions fired; never: {dead:?}", all.len() - dead.len(), all.len());
    }
    if let Some((why, t)) = o.bad { println!("    {why}\n    {t:?}"); }
    good
}

fn main() {
    use Flaw::*;
    // Each safeguard, on the scenario where it means something.
    let plan: [(u8, Flaw); 32] = [
        (0, None), (1, None), (2, None), (3, None), (4, None), (5, None), (6, None),
        (0, NoTlbWait), (0, NoDrainWait), (0, MintWhileEnding), (0, NoCascade), (0, ClearBeforeChildren),
        (0, FreeWhileLent), (0, DeathKeepsDependents), (0, ReleaseTrustsHolder), (0, NoDeadline),
        (0, LendToDeadStream), (0, ProviderBlocks), (0, StreamIgnoresSmmu),
        (2, ForcePeer), (2, ParentIgnoresPin), (2, WaitForUnconfined), (3, WaitForUnconfined), (3, DriverLies),
        (4, SecondLendReplaces), (4, CollectAllMembers), (4, FreeOnAnyDeath), (4, FreeWhileLent), (4, DriverLies),
        (5, SecondLendReplaces), (6, CollectAllMembers), (6, DriverLies),
    ];
    let only = std::env::args().nth(1);
    let mut wrong = 0;
    for (scn, f) in plan {
        let name = SCENARIOS[scn as usize].name;
        if only.as_deref().is_some_and(|o| o != format!("{f:?}") && o != name) { continue }
        if !report(scn, f) { wrong += 1 }
    }
    std::process::exit(wrong);
}
