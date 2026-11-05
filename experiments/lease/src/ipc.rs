//! Calls that carry capabilities, and the one wait.
//!
//! The kernel code for Q-3, Q-4 and Q-5, written as `lib.rs` and `domains.rs`
//! are: no allocation, no `unsafe`, indices and not pointers. `check-ipc`
//! explores every state of a small machine with this code in it.
//!
//! A call is synchronous, so the queue on an Endpoint is bounded by the
//! threads that can call. A gift stays in its sender's slot until it is
//! received, so a call that fails needs nothing handed back. A slot for the
//! reply's gift is reserved at `call`, so a client can't make a server's reply
//! fail by filling its own table.
//!
//! A WaitSet member can be queued only once, because a Signal coalesces. So
//! the ready queue can't outgrow the members, and it is paid for when they
//! are added: nothing here can run out at the moment an interrupt arrives.

pub const DOMAINS: usize = 3;
pub const SLOTS: usize = 3;
pub const MEMBERS: usize = 2;
/// The one server in this model.
pub const SERVER: usize = 1;

/// What a slot can hold. `Client` is a capability to the Endpoint, and a Token
/// stands for any other capability, whose identity the checker follows.
#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub enum Held { Client, Token(u8) }

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub struct Slot { pub held: Held, pub in_flight: bool }

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub enum Thread {
    Idle,
    /// Blocked in `call`.
    Calling,
    /// `call` has an answer, not yet returned to the caller.
    Answered { ok: bool },
    /// Blocked in `wait`.
    Parked,
    /// `wait` has been woken, not yet returned.
    Woken,
}

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub struct Domain {
    pub alive: bool,
    /// Bumped when the slot is reused, so a stale reply can't land on the new
    /// occupant.
    pub generation: u8,
    pub slots: [Option<Slot>; SLOTS],
    /// Slots set aside for gifts in replies.
    pub reserved: u8,
    pub thread: Thread,
}

/// A call on the Endpoint. `gift` is the caller's slot holding what it gives.
#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub struct Msg { pub from: u8, pub generation: u8, pub gift: Option<u8> }

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub struct Member { pub key: u8, pub source: Source, pub queued: bool }

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub enum Source { Signal, NoSenders }

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum No { Dead, Busy, Stale, Gone, Nothing, Full }

/// A safeguard removed on purpose. The checker must catch each one.
#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub enum Flaw {
    None,
    /// A gift leaves its sender at `call`, and is lost if the call fails.
    GiftTakenAtCall,
    /// A gift is copied to the receiver and left with the sender too.
    GiftCopied,
    /// A server's death doesn't answer the calls it was holding.
    DeathLeavesCallers,
    /// A dropped reply isn't answered.
    DroppedReplyLeavesCaller,
    /// A reply names a slot, whoever is in it now.
    ReplyNoGeneration,
    /// No slot is reserved at `call`, so a reply's gift can find none.
    NoReserve,
    /// `recv` with no room takes the gift anyway, and drops it.
    FullTableDropsGift,
    /// Raising doesn't wake a parked waiter.
    NoWakeOnRaise,
    /// A member stays marked queued after delivery, so later raises are lost.
    QueuedStaysSet,
    /// Every raise queues, with no coalescing.
    NoCoalesce,
    /// A member can be removed with an entry still in the queue.
    RemoveLeavesQueued,
    /// A capability in flight isn't counted as a sender.
    InFlightNotCounted,
    /// A dead domain's capabilities aren't uncounted.
    DeathKeepsSenders,
    /// Watching for no-senders after it happened sees nothing.
    WatchMissesPast,
}

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub struct Kernel {
    pub domains: [Domain; DOMAINS],
    /// Calls waiting to be received: one per caller at most.
    pub calls: [Option<Msg>; DOMAINS],
    /// The call the server has received and not answered.
    pub active: Option<Msg>,
    /// Client capabilities in existence, as the kernel counts them.
    pub senders: u8,
    pub noticed: bool,
    pub members: [Option<Member>; MEMBERS],
    /// The ready queue. Longer than it needs to be, so that `NoCoalesce`
    /// shows up as a length and not as a crash.
    pub ready: [Option<u8>; 4],
    /// Only `GiftTakenAtCall` puts anything here: a gift held by no one.
    pub limbo: Option<Held>,
    pub flaw: Flaw,
}

const EMPTY: Domain = Domain { alive: false, generation: 0, slots: [None; SLOTS], reserved: 0, thread: Thread::Idle };

impl Kernel {
    pub fn new(flaw: Flaw) -> Self {
        let mut domains = [EMPTY; DOMAINS];
        for d in &mut domains { d.alive = true }
        Kernel { domains, calls: [None; DOMAINS], active: None, senders: 0, noticed: false,
                 members: [None; MEMBERS], ready: [None; 4], limbo: None, flaw }
    }

    /// For setting up a machine: a capability placed at the start.
    pub fn place(&mut self, d: usize, s: usize, held: Held) {
        self.domains[d].slots[s] = Some(Slot { held, in_flight: false });
        if held == Held::Client { self.senders += 1 }
    }

    fn free_slot(&self, d: usize) -> Option<usize> {
        let x = &self.domains[d];
        let free = x.slots.iter().filter(|s| s.is_none()).count();
        if free <= x.reserved as usize { return None }
        x.slots.iter().position(|s| s.is_none())
    }

    pub fn call(&mut self, from: usize, gift: Option<usize>) -> Result<(), No> {
        let d = self.domains[from];
        if !d.alive || d.thread != Thread::Idle { return Err(No::Busy) }
        if !self.domains[SERVER].alive { return Err(No::Gone) }
        if let Some(g) = gift {
            let Some(s) = d.slots[g] else { return Err(No::Nothing) };
            if s.in_flight { return Err(No::Busy) }
        }
        if self.flaw != Flaw::NoReserve {
            if self.free_slot(from).is_none() { return Err(No::Full) }
            self.domains[from].reserved += 1;
        }
        let mut m = Msg { from: from as u8, generation: d.generation, gift: gift.map(|g| g as u8) };
        if let Some(g) = gift {
            if self.flaw == Flaw::GiftTakenAtCall {
                // Modelled as flight from nowhere: the slot empties now.
                let held = self.domains[from].slots[g].unwrap().held;
                self.domains[from].slots[g] = None;
                self.limbo = Some(held);
                m.gift = None;
            } else {
                self.domains[from].slots[g].as_mut().unwrap().in_flight = true;
                if self.flaw == Flaw::InFlightNotCounted
                    && self.domains[from].slots[g].unwrap().held == Held::Client { self.lose_sender() }
            }
        }
        self.domains[from].thread = Thread::Calling;
        self.calls[from] = Some(m);
        Ok(())
    }

    /// The server takes the next call. A gift needs room here: with none it
    /// stays queued, and the server can make room and try again.
    pub fn recv(&mut self) -> Result<u8, No> {
        if !self.domains[SERVER].alive { return Err(No::Dead) }
        if self.active.is_some() { return Err(No::Busy) }
        let Some(i) = (0..DOMAINS).find(|&i| self.calls[i].is_some()) else { return Err(No::Nothing) };
        let m = self.calls[i].unwrap();
        if let Some(g) = m.gift {
            let held = self.domains[i].slots[g as usize].unwrap().held;
            match self.free_slot(SERVER) {
                Some(s) => self.domains[SERVER].slots[s] = Some(Slot { held, in_flight: false }),
                None if self.flaw == Flaw::FullTableDropsGift => {
                    self.domains[i].slots[g as usize] = None;
                    self.calls[i] = None;
                    self.active = Some(Msg { gift: None, ..m });
                    if held == Held::Client { self.lose_sender() }
                    return Ok(i as u8);
                }
                None => return Err(No::Full),
            }
            if self.flaw != Flaw::GiftCopied { self.domains[i].slots[g as usize] = None }
            else { self.domains[i].slots[g as usize].as_mut().unwrap().in_flight = false }
            if self.flaw == Flaw::InFlightNotCounted && held == Held::Client { self.senders += 1 }
            if self.flaw == Flaw::GiftCopied && held == Held::Client { self.senders += 1 }
        } else if let Some(held) = self.limbo.take() {
            match self.free_slot(SERVER) {
                Some(s) => self.domains[SERVER].slots[s] = Some(Slot { held, in_flight: false }),
                None => { self.limbo = Some(held); return Err(No::Full) }
            }
        }
        self.calls[i] = None;
        self.active = Some(Msg { gift: None, ..m });
        Ok(i as u8)
    }

    /// Answers the active call. A gift moves into the slot the caller set
    /// aside. `Stale` leaves the gift with the server.
    pub fn reply(&mut self, gift: Option<usize>) -> Result<(), No> {
        if !self.domains[SERVER].alive { return Err(No::Dead) }
        let Some(m) = self.active else { return Err(No::Nothing) };
        if let Some(g) = gift {
            let Some(s) = self.domains[SERVER].slots[g] else { return Err(No::Nothing) };
            if s.in_flight { return Err(No::Busy) }
        }
        self.active = None;
        let to = m.from as usize;
        let d = self.domains[to];
        if (!d.alive || d.generation != m.generation) && self.flaw != Flaw::ReplyNoGeneration { return Err(No::Stale) }
        if let Some(g) = gift {
            let s = self.domains[SERVER].slots[g].unwrap();
            self.domains[SERVER].slots[g] = None;
            // Reserved, so this can't fail.
            match self.domains[to].slots.iter().position(|x| x.is_none()) {
                Some(i) => self.domains[to].slots[i] = Some(s),
                None => if s.held == Held::Client { self.lose_sender() },
            }
        }
        if self.flaw != Flaw::NoReserve { self.domains[to].reserved = self.domains[to].reserved.saturating_sub(1) }
        self.domains[to].thread = Thread::Answered { ok: true };
        Ok(())
    }

    /// The server gave up the reply without answering.
    pub fn drop_reply(&mut self) -> Result<(), No> {
        let Some(m) = self.active else { return Err(No::Nothing) };
        self.active = None;
        if self.flaw == Flaw::DroppedReplyLeavesCaller { return Ok(()) }
        self.fail_call(m);
        Ok(())
    }

    /// A caller's call has failed: it gets `Gone`, and its slot is free again.
    fn fail_call(&mut self, m: Msg) {
        let to = m.from as usize;
        if !self.domains[to].alive || self.domains[to].generation != m.generation { return }
        if let Some(g) = m.gift {
            let s = self.domains[to].slots[g as usize].as_mut().unwrap();
            s.in_flight = false;
            if self.flaw == Flaw::InFlightNotCounted && s.held == Held::Client { self.senders += 1 }
        }
        if self.flaw != Flaw::NoReserve { self.domains[to].reserved = self.domains[to].reserved.saturating_sub(1) }
        self.domains[to].thread = Thread::Answered { ok: false };
    }

    /// `call` returns to its caller.
    pub fn returned(&mut self, d: usize) -> Result<bool, No> {
        let Thread::Answered { ok } = self.domains[d].thread else { return Err(No::Nothing) };
        self.domains[d].thread = Thread::Idle;
        Ok(ok)
    }

    pub fn close(&mut self, d: usize, s: usize) -> Result<(), No> {
        if !self.domains[d].alive { return Err(No::Dead) }
        let Some(x) = self.domains[d].slots[s] else { return Err(No::Nothing) };
        if x.in_flight { return Err(No::Busy) }
        self.domains[d].slots[s] = None;
        if x.held == Held::Client { self.lose_sender() }
        Ok(())
    }

    fn lose_sender(&mut self) {
        self.senders = self.senders.saturating_sub(1);
        if self.senders == 0 && !self.noticed {
            self.noticed = true;
            self.fire(Source::NoSenders);
        }
    }

    /// Everything a domain held goes, its queued call is withdrawn, and if it
    /// was the server every caller gets its answer.
    pub fn die(&mut self, d: usize) {
        if !self.domains[d].alive { return }
        self.domains[d].alive = false;
        // A gift in flight is still in this domain's slot, and goes with it.
        if self.calls[d].take().is_some() { self.limbo = None }
        if d == SERVER {
            let active = self.active.take();
            if self.flaw != Flaw::DeathLeavesCallers {
                if let Some(m) = active { self.fail_call(m) }
                for i in 0..DOMAINS {
                    if let Some(m) = self.calls[i].take() { self.fail_call(m) }
                }
            }
            self.members = [None; MEMBERS];
            self.ready = [None; 4];
        }
        for s in 0..SLOTS {
            if let Some(x) = self.domains[d].slots[s].take() {
                let counted = !(self.flaw == Flaw::InFlightNotCounted && x.in_flight);
                if x.held == Held::Client && counted && self.flaw != Flaw::DeathKeepsSenders { self.lose_sender() }
            }
        }
        self.domains[d].reserved = 0;
        self.domains[d].thread = Thread::Idle;
    }

    /// A new occupant of a dead domain's slot.
    pub fn respawn(&mut self, d: usize) -> Result<(), No> {
        if self.domains[d].alive || d == SERVER { return Err(No::Nothing) }
        let generation = self.domains[d].generation.wrapping_add(1);
        self.domains[d] = Domain { alive: true, generation, ..EMPTY };
        Ok(())
    }

    // ---- The one wait -----------------------------------------------------

    /// Adds a source. The ready queue's room was paid for with this.
    pub fn watch(&mut self, m: usize, key: u8, source: Source) -> Result<(), No> {
        if !self.domains[SERVER].alive { return Err(No::Dead) }
        if self.members[m].is_some() { return Err(No::Busy) }
        self.members[m] = Some(Member { key, source, queued: false });
        // A source that has already happened must not be missed.
        if source == Source::NoSenders && self.noticed && self.flaw != Flaw::WatchMissesPast { self.fire_member(m) }
        Ok(())
    }

    pub fn unwatch(&mut self, m: usize) -> Result<(), No> {
        if !self.domains[SERVER].alive { return Err(No::Dead) }
        let Some(x) = self.members[m] else { return Err(No::Nothing) };
        self.members[m] = None;
        if self.flaw != Flaw::RemoveLeavesQueued {
            let mut q = [None; 4];
            let mut n = 0;
            for e in self.ready { if e.is_some() && e != Some(x.key) { q[n] = e; n += 1 } }
            self.ready = q;
        }
        Ok(())
    }

    pub fn raise(&mut self) { self.fire(Source::Signal) }

    fn fire(&mut self, source: Source) {
        for m in 0..MEMBERS {
            if self.members[m].is_some_and(|x| x.source == source) { self.fire_member(m) }
        }
    }

    fn fire_member(&mut self, m: usize) {
        let x = self.members[m].as_mut().unwrap();
        if x.queued && self.flaw != Flaw::NoCoalesce { return }
        x.queued = true;
        let key = x.key;
        if let Some(i) = self.ready.iter().position(|e| e.is_none()) { self.ready[i] = Some(key) }
        if self.domains[SERVER].thread == Thread::Parked && self.flaw != Flaw::NoWakeOnRaise {
            self.domains[SERVER].thread = Thread::Woken;
        }
    }

    /// Takes what's ready, or parks if nothing is.
    pub fn wait(&mut self) -> Result<Option<u8>, No> {
        if !self.domains[SERVER].alive { return Err(No::Dead) }
        if self.domains[SERVER].thread != Thread::Idle { return Err(No::Busy) }
        match self.take() {
            Some(k) => Ok(Some(k)),
            None => { self.domains[SERVER].thread = Thread::Parked; Ok(None) }
        }
    }

    /// A woken waiter returns with what's ready.
    pub fn resume(&mut self) -> Result<Option<u8>, No> {
        if self.domains[SERVER].thread != Thread::Woken { return Err(No::Nothing) }
        self.domains[SERVER].thread = Thread::Idle;
        Ok(self.take())
    }

    /// The deadline passed. What's ready stays ready.
    pub fn timeout(&mut self) -> Result<(), No> {
        if self.domains[SERVER].thread != Thread::Parked { return Err(No::Nothing) }
        // A parked thread's queue is always empty, because whatever arrives
        // wakes it first. So a timeout has nothing to lose.
        self.domains[SERVER].thread = Thread::Idle;
        Ok(())
    }

    fn take(&mut self) -> Option<u8> {
        let k = self.ready[0]?;
        for i in 1..4 { self.ready[i - 1] = self.ready[i] }
        self.ready[3] = None;
        if self.flaw != Flaw::QueuedStaysSet {
            for m in self.members.iter_mut().flatten() { if m.key == k { m.queued = false } }
        }
        Some(k)
    }
}
