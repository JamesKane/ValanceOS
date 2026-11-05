//! The kernel's revocation core: leases, and what depends on them.
//!
//! This is meant to be the code a kernel would run, not a model of it: no
//! allocation, no `unsafe`, indices instead of pointers, hardware behind
//! `Hal`. `src/bin/check.rs` drives it through every reachable state.
//!
//! The kernel knows no clocks and no power. A lease is a node in a graph, and
//! what it enforces is order: nobody is told a supply may be cut until
//! everything that depends on the supply has been stopped.
#![no_std]
#![forbid(unsafe_code)]

pub mod domains;
pub mod ipc;

pub const LEASES: usize = 7;
pub const WINDOWS: usize = 4;
pub const STREAMS: usize = 2;
pub const PEERS: usize = 1;
pub const MEMS: usize = 2;
pub const PARENTS: usize = 2;

pub type L = u8;
pub type W = u8;
pub type S = u8;
pub type M = u8;
pub type P = u8;

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub enum Dom { Kernel, Id(u8) }

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub enum State {
    Free,
    /// The provider guarantees the condition.
    Held,
    /// The holder has been asked to stop, and has a deadline.
    Quiescing,
    /// Its own dependents are being torn down.
    Severing,
    /// Everything the kernel can stop has stopped, and a peer that can't be
    /// forced hasn't. **The provider must not cut.** Leaves if the peer acks.
    Pinned,
    /// Nothing depends on it. The provider may cut.
    Clear,
    Ended,
}

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub struct Lease {
    pub state: State,
    pub parents: [Option<L>; PARENTS],
    /// `None`: a bundle, or a provider that has died.
    pub provider: Option<Dom>,
    pub holder: Dom,
    /// The deadline has passed.
    pub forced: bool,
}

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub enum Dep {
    None,
    Live,
    Stopping,
    /// An unconfined Master nothing can abort. It doesn't hold up `Clear`,
    /// since only the cut can stop it, but its Loans stay out until a
    /// provider reports the block reset.
    Loose,
    Gone,
}

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub struct Dependent { pub state: Dep, pub lease: L }

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub struct Mem {
    /// Not yet freed.
    pub live: bool,
    /// One bit per domain that holds a capability to it.
    pub holders: u8,
    /// One bit per stream with a Loan on it. It goes back only when this and
    /// `holders` are both empty, so it outlives whoever made it.
    pub lent: u8,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Refused { NotHeld, NotProvider, Busy, Dead, Exhausted }

/// A safeguard removed on purpose. The checker must catch each one, or it
/// proves nothing. Would not survive into a real kernel.
#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub enum Flaw {
    None,
    NoTlbWait,
    NoDrainWait,
    MintWhileEnding,
    NoCascade,
    ClearBeforeChildren,
    FreeWhileLent,
    DeathKeepsDependents,
    ReleaseTrustsHolder,
    NoDeadline,
    LendToDeadStream,
    /// 04's rule, "a deadline always wins", applied to a foreign peer.
    ForcePeer,
    /// 04's rule, "abort, then wait to drain", applied to an unconfined Master.
    WaitForUnconfined,
    /// A pinned lease reported as clear to its parent.
    ParentIgnoresPin,
    /// A Loan on memory that already has one takes its place: `lent` as one
    /// stream, not a set.
    SecondLendReplaces,
    /// One stream's teardown collects every Master's Loans.
    CollectAllMembers,
    /// The first holder to die takes the memory with it, as a single owner did.
    FreeOnAnyDeath,
    /// Not in this crate: the driver of an unconfined Master lies (rule 9).
    DriverLies,
    ProviderBlocks,
    /// Not in this crate: the checker builds the Stream's bundle without the
    /// SMMU's lease.
    StreamIgnoresSmmu,
}

pub trait Hal {
    fn map(&mut self, w: W);
    fn unmap(&mut self, w: W);
    /// No core holds a translation for `w`.
    fn tlb_clean(&self, w: W) -> bool;
    fn stream_enable(&mut self, s: S);
    fn stream_abort(&mut self, s: S);
    /// Every transaction of an aborted stream has finished.
    fn stream_drained(&self, s: S) -> bool;
    /// Asks a foreign peer to stop, as the SMEM stop state does.
    fn peer_stop(&mut self, p: P);
    fn peer_stopped(&self, p: P) -> bool;
    fn iommu_map(&mut self, s: S, m: M);
    fn iommu_unmap(&mut self, s: S, m: M);
    fn free(&mut self, m: M);
}

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub struct Graph {
    pub leases: [Lease; LEASES],
    pub windows: [Dependent; WINDOWS],
    pub streams: [Dependent; STREAMS],
    /// Nothing translates this stream, so nothing can abort it.
    pub unconfined: [bool; STREAMS],
    pub peers: [Dependent; PEERS],
    pub mems: [Mem; MEMS],
    pub flaw: Flaw,
}

const FREE: Lease = Lease { state: State::Free, parents: [None; PARENTS], provider: None, holder: Dom::Kernel, forced: false };
const NO_DEP: Dependent = Dependent { state: Dep::None, lease: 0 };

fn bit(d: Dom) -> u8 { match d { Dom::Id(i) => 1 << i, Dom::Kernel => 0 } }

impl Graph {
    pub const fn new(flaw: Flaw) -> Self {
        Graph {
            leases: [FREE; LEASES],
            windows: [NO_DEP; WINDOWS],
            streams: [NO_DEP; STREAMS],
            unconfined: [false; STREAMS],
            peers: [NO_DEP; PEERS],
            mems: [Mem { live: false, holders: 0, lent: 0 }; MEMS],
            flaw,
        }
    }

    fn is_child(&self, c: usize, l: L) -> bool {
        self.leases[c].state != State::Free && self.leases[c].parents.contains(&Some(l))
    }

    fn state_of(&self, l: L) -> State { self.leases[l as usize].state }

    /// A dependent may be derived only from a lease nobody is ending.
    fn can_derive(&self, l: L) -> bool {
        match self.state_of(l) {
            State::Held => true,
            State::Quiescing | State::Severing | State::Pinned | State::Clear | State::Ended =>
                self.flaw == Flaw::MintWhileEnding,
            State::Free => false,
        }
    }

    pub fn mint_lease(
        &mut self, slot: L, provider: Option<Dom>, holder: Dom, parents: [Option<L>; PARENTS],
    ) -> Result<L, Refused> {
        if self.state_of(slot) != State::Free { return Err(Refused::Exhausted) }
        for p in parents.into_iter().flatten() {
            if !self.can_derive(p) { return Err(Refused::NotHeld) }
        }
        self.leases[slot as usize] = Lease { state: State::Held, parents, provider, holder, forced: false };
        Ok(slot)
    }

    pub fn mint_window(&mut self, w: W, l: L, hal: &mut impl Hal) -> Result<W, Refused> {
        if self.windows[w as usize].state != Dep::None { return Err(Refused::Exhausted) }
        if !self.can_derive(l) { return Err(Refused::NotHeld) }
        self.windows[w as usize] = Dependent { state: Dep::Live, lease: l };
        hal.map(w);
        Ok(w)
    }

    pub fn mint_stream(&mut self, s: S, l: L, hal: &mut impl Hal) -> Result<S, Refused> {
        // A stream that's gone can be minted again. Its Loans went with it.
        if !matches!(self.streams[s as usize].state, Dep::None | Dep::Gone) { return Err(Refused::Exhausted) }
        if !self.can_derive(l) { return Err(Refused::NotHeld) }
        self.streams[s as usize] = Dependent { state: Dep::Live, lease: l };
        hal.stream_enable(s);
        Ok(s)
    }

    /// Records a foreign peer that runs on this lease's supply.
    pub fn attach_peer(&mut self, p: P, l: L) { self.peers[p as usize] = Dependent { state: Dep::Live, lease: l } }

    /// Lends memory to a stream. A stream that is still live may take a
    /// Loan even while its lease ends: its teardown collects every Loan, so
    /// a check on the lease here would add nothing (the checker showed it).
    /// Any number of streams may hold Loans on one Memory, each from a domain
    /// that holds it.
    pub fn lend(&mut self, s: S, m: M, by: Dom, hal: &mut impl Hal) -> Result<(), Refused> {
        if self.streams[s as usize].state != Dep::Live && self.flaw != Flaw::LendToDeadStream {
            return Err(Refused::Dead);
        }
        let flaw = self.flaw;
        let mem = &mut self.mems[m as usize];
        if !mem.live || mem.holders & bit(by) == 0 || mem.lent & 1 << s != 0 { return Err(Refused::Busy) }
        if flaw == Flaw::SecondLendReplaces { mem.lent = 1 << s } else { mem.lent |= 1 << s }
        hal.iommu_map(s, m);
        Ok(())
    }

    /// Adds a holder: `attenuate`, as far as lifetime is concerned.
    pub fn share(&mut self, m: M, by: Dom, to: Dom) -> Result<(), Refused> {
        let mem = &mut self.mems[m as usize];
        if mem.holders & bit(by) == 0 { return Err(Refused::Busy) }
        mem.holders |= bit(to);
        Ok(())
    }

    pub fn close(&mut self, m: M, by: Dom) -> Result<(), Refused> {
        let mem = &mut self.mems[m as usize];
        if mem.holders & bit(by) == 0 { return Err(Refused::Busy) }
        mem.holders &= !bit(by);
        Ok(())
    }

    /// The holder says the device has finished with the memory.
    pub fn retire(&mut self, s: S, m: M, hal: &mut impl Hal) -> Result<(), Refused> {
        if self.mems[m as usize].lent & 1 << s == 0 { return Err(Refused::Busy) }
        if self.streams[s as usize].state != Dep::Live { return Err(Refused::Dead) }
        hal.iommu_unmap(s, m);
        self.mems[m as usize].lent &= !(1 << s);
        Ok(())
    }

    fn begin_quiesce(&mut self, l: L) {
        if self.state_of(l) == State::Held { self.leases[l as usize].state = State::Quiescing }
        if self.flaw == Flaw::NoCascade { return }
        for c in 0..LEASES {
            if self.is_child(c, l) && self.leases[c].state == State::Held { self.begin_quiesce(c as L) }
        }
    }

    /// A provider asks for its lease back. Holders below it get a deadline.
    pub fn end(&mut self, l: L, by: Dom) -> Result<(), Refused> {
        if self.leases[l as usize].provider != Some(by) { return Err(Refused::NotProvider) }
        if self.state_of(l) != State::Held { return Err(Refused::NotHeld) }
        self.begin_quiesce(l);
        Ok(())
    }

    /// The holder has stopped, or gives the lease up unasked. Whatever is
    /// derived from it by others keeps its own deadline.
    pub fn release(&mut self, l: L, by: Dom) -> Result<(), Refused> {
        let x = self.leases[l as usize];
        if x.holder != by { return Err(Refused::NotProvider) }
        if !matches!(x.state, State::Held | State::Quiescing) { return Err(Refused::NotHeld) }
        self.begin_quiesce(l);
        if self.flaw == Flaw::ReleaseTrustsHolder {
            for w in &mut self.windows {
                if w.lease == l && w.state == Dep::Live { w.state = Dep::Gone }
            }
        }
        self.leases[l as usize].state = State::Severing;
        Ok(())
    }

    /// The deadline passed. The kernel stops asking, and that covers
    /// providers too: one that never answers `Clear` must not hold up the
    /// parent. Nothing depends on a clear lease, so the worst outcome is a
    /// child supply left on while its parent is cut.
    pub fn expire(&mut self, l: L) {
        if self.flaw == Flaw::NoDeadline { return }
        if matches!(self.state_of(l), State::Quiescing | State::Severing | State::Pinned | State::Clear) { self.sever(l) }
    }

    fn sever(&mut self, l: L) {
        match self.state_of(l) {
            State::Held | State::Quiescing => self.leases[l as usize].state = State::Severing,
            State::Clear if self.flaw != Flaw::ProviderBlocks => self.leases[l as usize].state = State::Ended,
            _ => {}
        }
        // It only means something while there's still a peer to wait for.
        self.leases[l as usize].forced = matches!(self.state_of(l), State::Severing | State::Pinned);
        for c in 0..LEASES {
            if self.is_child(c, l) && !matches!(self.leases[c].state, State::Ended | State::Free) {
                self.sever(c as L);
            }
        }
    }

    pub fn domain_died(&mut self, d: Dom) {
        for l in 0..LEASES {
            let x = self.leases[l];
            if x.state == State::Free { continue }
            if x.provider == Some(d) {
                self.leases[l].provider = None;
                if x.state == State::Clear { self.leases[l].state = State::Ended }
            }
            if x.holder == d && matches!(x.state, State::Held | State::Quiescing) && self.flaw != Flaw::DeathKeepsDependents {
                self.begin_quiesce(l as L);
                self.leases[l].state = State::Severing;
            }
        }
        let flaw = self.flaw;
        for m in &mut self.mems {
            if flaw == Flaw::FreeOnAnyDeath && m.holders & bit(d) != 0 { m.holders = 0 }
            m.holders &= !bit(d);
        }
    }

    /// The provider has cut, or chosen not to. `reset` says the block is
    /// really off, and is the only thing that ends a Loose stream: nothing
    /// else can be known about an unconfined Master.
    pub fn provider_done(&mut self, l: L, by: Dom, reset: bool, hal: &mut impl Hal) -> Result<(), Refused> {
        let x = &mut self.leases[l as usize];
        if x.provider != Some(by) { return Err(Refused::NotProvider) }
        if x.state != State::Clear { return Err(Refused::NotHeld) }
        x.state = State::Ended;
        if reset {
            for s in 0..STREAMS {
                let d = self.streams[s];
                if d.state == Dep::Loose && self.is_under(d.lease, l) {
                    self.collect_loans(s as S, hal);
                    self.streams[s].state = Dep::Gone;
                }
            }
        }
        Ok(())
    }

    fn is_under(&self, l: L, ancestor: L) -> bool {
        l == ancestor || self.leases[l as usize].parents.into_iter().flatten().any(|p| self.is_under(p, ancestor))
    }

    fn collect_loans(&mut self, s: S, hal: &mut impl Hal) {
        for m in 0..MEMS {
            if self.mems[m].lent & 1 << s != 0 {
                hal.iommu_unmap(s, m as M);
                if self.flaw == Flaw::CollectAllMembers { self.mems[m].lent = 0 }
                self.mems[m].lent &= !(1 << s);
            }
        }
    }

    fn children_ended(&self, l: L) -> bool {
        (0..LEASES).all(|c| !self.is_child(c, l) || self.leases[c].state == State::Ended)
    }

    /// Every child has either ended or is pinned, with at least one pinned.
    fn child_pinned(&self, l: L) -> bool {
        let pin = |c: usize| self.is_child(c, l) && self.leases[c].state == State::Pinned;
        (0..LEASES).any(pin)
            && (0..LEASES).all(|c| !self.is_child(c, l) || matches!(self.leases[c].state, State::Ended | State::Pinned))
    }

    /// Does one bounded unit of pending work, and says whether there was
    /// any. A kernel calls this until it returns false, with preemption
    /// points between calls.
    pub fn advance(&mut self, hal: &mut impl Hal) -> bool {
        // Kernel-held leases have no one to ask. They stop as soon as what
        // needs them has.
        for l in 0..LEASES {
            let x = self.leases[l];
            if x.state == State::Quiescing && x.holder == Dom::Kernel && self.children_ended(l as L) {
                self.leases[l].state = State::Severing;
                return true;
            }
        }
        for l in 0..LEASES {
            if self.leases[l].state == State::Severing && self.sever_one(l as L, hal) { return true }
            if self.leases[l].state == State::Pinned && self.unpin(l as L, hal) { return true }
        }
        for m in 0..MEMS {
            let x = self.mems[m];
            let lent_ok = self.flaw == Flaw::FreeWhileLent || x.lent == 0;
            if x.live && x.holders == 0 && lent_ok {
                hal.free(m as M);
                self.mems[m] = Mem { live: false, holders: 0, lent: 0 };
                return true;
            }
        }
        false
    }

    fn sever_one(&mut self, l: L, hal: &mut impl Hal) -> bool {
        for w in 0..WINDOWS {
            let d = self.windows[w];
            if d.lease != l { continue }
            match d.state {
                Dep::Live => {
                    hal.unmap(w as W);
                    self.windows[w].state = if self.flaw == Flaw::NoTlbWait { Dep::Gone } else { Dep::Stopping };
                    return true;
                }
                Dep::Stopping if hal.tlb_clean(w as W) => {
                    self.windows[w].state = Dep::Gone;
                    return true;
                }
                _ => {}
            }
        }
        for s in 0..STREAMS {
            let d = self.streams[s];
            if d.lease != l { continue }
            match d.state {
                Dep::Live if self.unconfined[s] && self.flaw != Flaw::WaitForUnconfined => {
                    self.streams[s].state = Dep::Loose;
                    return true;
                }
                Dep::Live => {
                    hal.stream_abort(s as S);
                    self.streams[s].state = Dep::Stopping;
                    return true;
                }
                Dep::Stopping if self.flaw == Flaw::NoDrainWait || hal.stream_drained(s as S) => {
                    self.collect_loans(s as S, hal);
                    self.streams[s].state = Dep::Gone;
                    return true;
                }
                _ => {}
            }
        }
        for p in 0..PEERS {
            let d = self.peers[p];
            if d.lease != l { continue }
            match d.state {
                Dep::Live => {
                    hal.peer_stop(p as P);
                    self.peers[p].state = Dep::Stopping;
                    return true;
                }
                Dep::Stopping if hal.peer_stopped(p as P) => {
                    self.peers[p].state = Dep::Gone;
                    return true;
                }
                Dep::Stopping if self.flaw == Flaw::ForcePeer && self.leases[l as usize].forced => {
                    self.peers[p].state = Dep::Gone;
                    return true;
                }
                _ => {}
            }
        }
        let stopped = self.windows.iter().chain(self.streams.iter())
            .all(|d| d.lease != l || matches!(d.state, Dep::None | Dep::Gone | Dep::Loose));
        let waiting = self.peers.iter().any(|d| d.lease == l && d.state == Dep::Stopping);
        if !stopped { return false }
        // A deadline can't stop a peer, so it gives up on the cut instead.
        if self.leases[l as usize].forced && (waiting || self.child_pinned(l)) {
            if self.flaw == Flaw::ParentIgnoresPin && !waiting {
                self.leases[l as usize].state = State::Clear;
                return true;
            }
            self.leases[l as usize].state = State::Pinned;
            return true;
        }
        if !waiting && (self.flaw == Flaw::ClearBeforeChildren || self.children_ended(l)) {
            let x = &mut self.leases[l as usize];
            x.state = if x.provider.is_some() { State::Clear } else { State::Ended };
            x.forced = false;
            return true;
        }
        false
    }

    /// A peer acked late, or a pinned child came free.
    fn unpin(&mut self, l: L, hal: &mut impl Hal) -> bool {
        for p in 0..PEERS {
            let d = self.peers[p];
            if d.lease == l && d.state == Dep::Stopping && hal.peer_stopped(p as P) {
                self.peers[p].state = Dep::Gone;
                return true;
            }
        }
        let waiting = self.peers.iter().any(|d| d.lease == l && d.state == Dep::Stopping);
        if !waiting && self.children_ended(l) {
            self.leases[l as usize].state = State::Severing;
            self.leases[l as usize].forced = false;
            return true;
        }
        false
    }
}
