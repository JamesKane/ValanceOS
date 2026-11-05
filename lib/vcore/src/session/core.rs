//! CDS §6 as a pure state machine: IDs, error tiers, lifetimes, event classes,
//! bounded queues. No kernel in here. Cells come through `Cells`, so this runs
//! on a host, under `experiments/session`'s checker, and it's the same code
//! that runs on a Link.
//!
//! Everything is allocated in `new`. After that nothing here allocates, which
//! is CDS 19.3, and `tests/session.rs` measures it.
use alloc::{collections::VecDeque, vec::Vec};
use super::wire::*;

/// A ring, from one side.
pub trait Cells {
    fn capacity(&self) -> u32;
    fn room(&mut self) -> Result<u32, Violation>;
    fn push(&mut self, c: Cell) -> Result<(), Violation>;
    fn pop(&mut self) -> Result<Option<Cell>, Violation>;
}

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub enum Side { Client, Service }

/// What a full queue of Reliable events does. A client is told (CDS 6.16). A
/// service must neither buffer nor disconnect (CDS 6.15).
#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub struct Limits {
    pub max_message: u32,
    /// Reliable messages queued, beyond replies.
    pub reliable: u16,
    /// State and Accumulate entries queued: the most distinct keys pending.
    pub coalesced: u16,
    /// Calls outstanding each way. Both sides agree this at open, and it's
    /// what lets a reply always have a place.
    pub calls: u16,
    pub objects: u16,
}

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub enum Error {
    /// Full, for now. Nothing was sent (CDS 6.16).
    WouldBlock,
    /// Larger than this session's messages. Use Memory.
    TooBig,
    /// The object has gone. A benign race, not a mistake (CDS 6.11).
    Gone,
    /// The object has failed, with this reason (CDS 6.8).
    Failed(u16),
    /// This client's quota is spent (CDS 5.11).
    Quota,
    /// Not this side's to do.
    NotOwner,
    /// The session has ended.
    Closed(Violation),
}

pub const STATUS_OK: u16 = 0;
pub const STATUS_GONE: u16 = 1;
/// An object's failure reason, as a call to it answers: this plus the reason.
pub const STATUS_FAILED: u16 = 2;

/// What arrived.
#[derive(Debug, PartialEq, Eq)]
pub enum Event<'a> {
    Request { object: u64, opcode: u16, class: Class, call: u64, refs: &'a [u8], body: &'a [u8] },
    Reply { call: u64, status: u16, refs: &'a [u8], body: &'a [u8] },
    /// An object failed, and accepts only its destructor now.
    Failed { object: u64, reason: u16 },
    Destroyed { object: u64 },
    /// Reliable events were lost while this side wasn't reading, so it must
    /// fetch current state again (CDS 6.15).
    Reset,
    /// A message was discarded unread. Its CapRefs have to be released.
    Release { refs: &'a [u8] },
}

#[cfg(feature = "seeded")]
#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub enum Flaw {
    None,
    /// IDs restart below the high-water mark after a destroy.
    ReuseIds,
    /// A message to a destroyed object ends the session.
    DestroyedIsFatal,
    /// A call to a destroyed object isn't answered.
    NoGoneAnswer,
    /// A failed object goes on taking requests.
    FailedAcceptsRequests,
    /// Every State event takes a new entry.
    StateGrows,
    /// A newer State leaves the older value in place.
    StateKeepsOld,
    /// Replies queue with everything else, so a full queue can lose one.
    NoReplySlots,
    /// Overflow drops events and says nothing.
    NoReset,
    /// A failed creation is forgotten by the sender.
    IgnoreFailed,
    /// Not a flaw in the protocol: `canon` leaves out something live, which
    /// the checker's audit has to notice.
    CanonForgetsReset,
}
#[cfg(feature = "seeded")]
macro_rules! flawed { ($s:expr, $f:ident) => { $s.flaw == Flaw::$f } }
#[cfg(not(feature = "seeded"))]
macro_rules! flawed { ($s:expr, $f:ident) => { false } }

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
struct Object { id: u64, failed: Option<u16> }

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
enum Kind { Reply, Reliable, Coalesced }

#[derive(Clone, PartialEq, Eq, Hash, Debug)]
struct Entry { kind: Kind, class: Class, object: u64, opcode: u16, key: u64, bytes: Vec<u8> }

#[derive(Clone, Debug)]
pub struct Session<T> {
    side: Side,
    limits: Limits,
    ring: T,
    closed: Option<Violation>,
    /// The next ID this side will use.
    next_id: u64,
    /// The highest the peer has announced.
    peer_high: u64,
    next_call: u64,
    objects: Vec<Object>,
    /// Calls of ours not yet answered.
    pending: Vec<u64>,
    /// Calls of the peer's this side owes an answer.
    owed: u16,
    slots: Vec<Entry>,
    free: Vec<u16>,
    order: VecDeque<u16>,
    queued_reliable: u16,
    queued_coalesced: u16,
    reset_due: bool,
    rx: Vec<u8>,
    rx_need: u32,
    rx_done: bool,
    discarding: bool,
    #[cfg(feature = "seeded")]
    pub flaw: Flaw,
}

impl<T: Cells> Session<T> {
    /// `None` if the ring can't hold the largest message, or there's no memory.
    pub fn new(side: Side, limits: Limits, ring: T) -> Option<Self> {
        if limits.max_message > MAX_MESSAGE || (limits.max_message as usize) < HEADER_BYTES { return None }
        if cells(limits.max_message as usize) > ring.capacity() { return None }
        let total = limits.reliable as usize + limits.coalesced as usize + limits.calls as usize;
        let mut slots = Vec::new();
        slots.try_reserve_exact(total).ok()?;
        for _ in 0..total {
            let mut bytes = Vec::new();
            bytes.try_reserve_exact(limits.max_message as usize).ok()?;
            slots.push(Entry { kind: Kind::Reliable, class: Class::Reliable, object: 0, opcode: 0, key: 0, bytes });
        }
        let mut free = Vec::new();
        free.try_reserve_exact(total).ok()?;
        free.extend((0..total as u16).rev());
        let mut order = VecDeque::new();
        order.try_reserve_exact(total).ok()?;
        let mut objects = Vec::new();
        objects.try_reserve_exact(limits.objects as usize + 1).ok()?;
        objects.push(Object { id: 0, failed: None });
        let mut pending = Vec::new();
        pending.try_reserve_exact(limits.calls as usize).ok()?;
        let mut rx = Vec::new();
        rx.try_reserve_exact(cells(limits.max_message as usize) as usize * CELL_BYTES).ok()?;
        // Client IDs are even and service IDs odd, and 0 is the root (CDS 6.3).
        let next_id = match side { Side::Client => 2, Side::Service => 1 };
        Some(Session { side, limits, ring, closed: None, next_id, peer_high: 0, next_call: 1, objects, pending, owed: 0,
                       slots, free, order, queued_reliable: 0, queued_coalesced: 0, reset_due: false, rx, rx_need: 0, rx_done: false, discarding: false,
                       #[cfg(feature = "seeded")] flaw: Flaw::None })
    }

    pub fn ring(&mut self) -> &mut T { &mut self.ring }
    pub fn closed(&self) -> Option<Violation> { self.closed }
    fn live(&self) -> Result<(), Error> { self.closed.map_or(Ok(()), |v| Err(Error::Closed(v))) }
    fn close(&mut self, v: Violation) -> Violation { self.closed.get_or_insert(v); v }

    fn mine(&self, id: u64) -> bool { (id & 1 == 0) == (self.side == Side::Client) }
    fn find(&self, id: u64) -> Result<usize, usize> { self.objects.binary_search_by_key(&id, |o| o.id) }
    fn insert(&mut self, id: u64) -> Result<(), Error> {
        if self.objects.len() > self.limits.objects as usize { return Err(Error::Quota) }
        if let Err(i) = self.find(id) { self.objects.insert(i, Object { id, failed: None }) }
        Ok(())
    }

    /// A new object of this side's, announced by `opcode` on `parent`. Its ID
    /// is usable at once, so requests can follow with no round trip (CDS 6.10).
    /// The ID leads the body. One step, because an ID the peer hasn't heard of
    /// would end the session on first use: if it can't be announced, it doesn't
    /// exist.
    pub fn create(&mut self, parent: u64, opcode: u16, refs: &[u32], body: &[u8]) -> Result<u64, Error> {
        self.usable(parent)?;
        let id = self.next_id;
        self.insert(id)?;
        if let Err(e) = self.enqueue2(Kind::Reliable, Class::Reliable, parent, opcode, 0, 0, refs, &id.to_le_bytes(), body) {
            if let Ok(i) = self.find(id) { self.objects.remove(i); }
            return Err(e);
        }
        self.next_id += 2;
        Ok(id)
    }

    /// The peer has announced `id`, in a message being handled now. `Quota`
    /// is a Tier 1 failure, and the caller says so with `refuse`.
    pub fn adopt(&mut self, id: u64) -> Result<(), Error> {
        self.live()?;
        if self.mine(id) || id == 0 || id <= self.peer_high { return Err(Error::Closed(self.close(Violation::Id))) }
        self.peer_high = id;
        self.insert(id)
    }

    /// Tells the peer an object it announced failed before it existed here.
    pub fn refuse(&mut self, id: u64, reason: u16) -> Result<(), Error> { self.notify(id, reason) }

    /// An object's Tier 1 failure, with a typed reason (CDS 6.8).
    pub fn fail(&mut self, id: u64, reason: u16) -> Result<(), Error> {
        self.live()?;
        let Ok(i) = self.find(id) else { return Err(Error::Gone) };
        self.objects[i].failed = Some(reason);
        self.notify(id, reason)
    }
    fn notify(&mut self, id: u64, reason: u16) -> Result<(), Error> {
        self.enqueue(Kind::Reliable, Class::Reliable, id, OP_FAILED, 0, 0, &[], &reason.to_le_bytes())
    }

    /// Destroys an object of this side's. No acknowledgement is needed,
    /// because IDs are never reused (CDS 6.11).
    pub fn destroy(&mut self, id: u64) -> Result<(), Error> {
        self.live()?;
        if !self.mine(id) || id == 0 { return Err(Error::NotOwner) }
        let Ok(i) = self.find(id) else { return Err(Error::Gone) };
        self.objects.remove(i);
        if flawed!(self, ReuseIds) { self.next_id = id }
        self.enqueue(Kind::Reliable, Class::Reliable, id, OP_DESTROY, 0, 0, &[], &[])
    }

    fn usable(&self, object: u64) -> Result<(), Error> {
        self.live()?;
        match self.find(object) {
            Ok(i) => match self.objects[i].failed { Some(r) if !flawed!(self, IgnoreFailed) => Err(Error::Failed(r)), _ => Ok(()) },
            Err(_) => Err(Error::Gone),
        }
    }

    /// A Reliable message with no reply.
    pub fn send(&mut self, object: u64, opcode: u16, refs: &[u32], body: &[u8]) -> Result<(), Error> {
        self.usable(object)?;
        self.enqueue(Kind::Reliable, Class::Reliable, object, opcode, 0, 0, refs, body)
    }

    /// A message that expects a reply. Returns the correlation number.
    pub fn call(&mut self, object: u64, opcode: u16, refs: &[u32], body: &[u8]) -> Result<u64, Error> {
        self.usable(object)?;
        if self.pending.len() >= self.limits.calls as usize { return Err(Error::WouldBlock) }
        let call = self.next_call;
        self.enqueue(Kind::Reliable, Class::Reliable, object, opcode, 0, call, refs, body)?;
        self.next_call += 1;
        self.pending.push(call);
        Ok(call)
    }

    /// Answers a call. There's always a place for this, because calls are
    /// limited and replies have their own slots. A call counts until its reply
    /// leaves, not until it's queued, or a peer that calls and never reads could
    /// fill those slots. `WouldBlock` is a service answering what nobody asked.
    pub fn reply(&mut self, object: u64, call: u64, status: u16, refs: &[u32], body: &[u8]) -> Result<(), Error> {
        self.live()?;
        let mut head = [0u8; 2];
        head.copy_from_slice(&status.to_le_bytes());
        let kind = if flawed!(self, NoReplySlots) { self.owed = self.owed.saturating_sub(1); Kind::Reliable } else { Kind::Reply };
        self.enqueue2(kind, Class::Reliable, object, OP_REPLY, 0, call, refs, &head, body)
    }

    /// CDS 6.13: a newer value replaces an undelivered older one.
    pub fn state(&mut self, object: u64, opcode: u16, key: u64, body: &[u8]) -> Result<(), Error> {
        self.usable(object)?;
        if !flawed!(self, StateGrows) {
            if let Some(i) = self.queued(Class::State, object, opcode, key) {
                if flawed!(self, StateKeepsOld) { return Ok(()) }
                return self.rewrite(i, Class::State, object, opcode, body);
            }
        }
        self.enqueue(Kind::Coalesced, Class::State, object, opcode, key, 0, &[], body)
    }

    /// CDS 6.13: undelivered values combine. `combine` gets the queued body,
    /// and the new one, which must be the same length.
    pub fn accumulate(&mut self, object: u64, opcode: u16, key: u64, body: &[u8], combine: fn(&mut [u8], &[u8])) -> Result<(), Error> {
        self.usable(object)?;
        if let Some(i) = self.queued(Class::Accumulate, object, opcode, key) {
            let e = &mut self.slots[i];
            if e.bytes.len() != HEADER_BYTES + body.len() { return Err(Error::TooBig) }
            combine(&mut e.bytes[HEADER_BYTES..], body);
            return Ok(());
        }
        self.enqueue(Kind::Coalesced, Class::Accumulate, object, opcode, key, 0, &[], body)
    }

    fn queued(&self, class: Class, object: u64, opcode: u16, key: u64) -> Option<usize> {
        self.order.iter().map(|i| *i as usize).find(|i| {
            let e = &self.slots[*i];
            e.kind == Kind::Coalesced && e.class == class && e.object == object && e.opcode == opcode && e.key == key
        })
    }
    fn rewrite(&mut self, i: usize, class: Class, object: u64, opcode: u16, body: &[u8]) -> Result<(), Error> {
        let size = HEADER_BYTES + body.len();
        if size > self.limits.max_message as usize { return Err(Error::TooBig) }
        let e = &mut self.slots[i];
        e.bytes.clear();
        e.bytes.resize(HEADER_BYTES, 0);
        Header { object, call: 0, size: size as u32, opcode, class, refs: 0 }.encode(&mut e.bytes);
        e.bytes.extend_from_slice(body);
        Ok(())
    }

    #[allow(clippy::too_many_arguments)]
    fn enqueue(&mut self, kind: Kind, class: Class, object: u64, opcode: u16, key: u64, call: u64, refs: &[u32], body: &[u8]) -> Result<(), Error> {
        self.enqueue2(kind, class, object, opcode, key, call, refs, &[], body)
    }
    #[allow(clippy::too_many_arguments)]
    fn enqueue2(&mut self, kind: Kind, class: Class, object: u64, opcode: u16, key: u64, call: u64, refs: &[u32], head: &[u8], body: &[u8]) -> Result<(), Error> {
        self.live()?;
        if refs.len() > u8::MAX as usize { return Err(Error::TooBig) }
        let size = HEADER_BYTES + refs.len() * 4 + head.len() + body.len();
        if size > self.limits.max_message as usize { return Err(Error::TooBig) }
        match kind {
            Kind::Reliable if self.queued_reliable >= self.limits.reliable => return self.overflow(),
            Kind::Coalesced if self.queued_coalesced >= self.limits.coalesced && !flawed!(self, StateGrows) => return Err(Error::Quota),
            _ => {}
        }
        let Some(i) = self.free.pop() else {
            if kind == Kind::Reply { return Err(Error::WouldBlock) }
            return self.overflow()
        };
        let e = &mut self.slots[i as usize];
        (e.kind, e.class, e.object, e.opcode, e.key) = (kind, class, object, opcode, key);
        e.bytes.clear();
        e.bytes.resize(HEADER_BYTES, 0);
        Header { object, call, size: size as u32, opcode, class, refs: refs.len() as u8 }.encode(&mut e.bytes);
        for r in refs { e.bytes.extend_from_slice(&r.to_le_bytes()) }
        e.bytes.extend_from_slice(head);
        e.bytes.extend_from_slice(body);
        self.order.push_back(i);
        match kind {
            Kind::Reliable => self.queued_reliable += 1,
            Kind::Coalesced => self.queued_coalesced += 1,
            Kind::Reply => {}
        }
        Ok(())
    }

    /// CDS 6.15. A client hears `WouldBlock`. A service can't buffer and can't
    /// disconnect, so it drops what's queued and promises a reset. Replies are
    /// kept: a call must always be answered.
    fn overflow(&mut self) -> Result<(), Error> {
        if self.side == Side::Client { return Err(Error::WouldBlock) }
        if !flawed!(self, NoReset) { self.reset_due = true }
        for _ in 0..self.order.len() {
            let i = self.order.pop_front().unwrap();
            if self.slots[i as usize].kind == Kind::Reliable {
                self.slots[i as usize].bytes.clear();
                self.free.push(i);
                self.queued_reliable -= 1;
            } else {
                self.order.push_back(i);
            }
        }
        Ok(())
    }

    /// True while a peer has stopped reading and a reset is owed.
    pub fn unresponsive(&self) -> bool { self.reset_due }

    /// Sends what fits. A message goes whole or waits.
    pub fn flush(&mut self) -> Result<(), Error> {
        self.live()?;
        while let Some(&i) = self.order.front() {
            let need = cells(self.slots[i as usize].bytes.len());
            let room = self.ring.room().map_err(|v| Error::Closed(self.close(v)))?;
            if room < need { return Ok(()) }
            for c in self.slots[i as usize].bytes.chunks(CELL_BYTES) {
                let c = pack(c);
                self.ring.push(c).map_err(|v| { self.closed.get_or_insert(v); Error::Closed(v) })?;
            }
            self.order.pop_front();
            let e = &mut self.slots[i as usize];
            e.bytes.clear();
            match e.kind {
                Kind::Reliable => self.queued_reliable -= 1,
                Kind::Coalesced => self.queued_coalesced -= 1,
                Kind::Reply => self.owed = self.owed.saturating_sub(1),
            }
            self.free.push(i);
        }
        if self.reset_due {
            let mut b = [0u8; HEADER_BYTES];
            Header { object: 0, call: 0, size: HEADER_BYTES as u32, opcode: OP_RESET, class: Class::Reliable, refs: 0 }.encode(&mut b);
            let room = self.ring.room().map_err(|v| Error::Closed(self.close(v)))?;
            if room >= 1 {
                self.ring.push(pack(&b)).map_err(|v| Error::Closed(self.close(v)))?;
                self.reset_due = false;
            }
        }
        Ok(())
    }

    /// Reads one whole message into `rx`. `Ok(false)` means none is complete.
    fn fill(&mut self) -> Result<bool, Violation> {
        loop {
            let Some(c) = self.ring.pop()? else { return Ok(false) };
            let mut b = [0u8; CELL_BYTES];
            unpack(&c, &mut b);
            if self.rx.is_empty() {
                let h = Header::decode(&b[..HEADER_BYTES], self.limits.max_message)?;
                self.rx_need = h.size;
            }
            self.rx.extend_from_slice(&b);
            if self.rx.len() >= self.rx_need as usize { return Ok(true) }
        }
    }

    /// Checks one whole message against what this side knows, and decides its
    /// fate. A benign race gets here too, so this must tell race from corruption.
    fn route(&mut self, h: Header) -> Result<Route, Error> {
        let body = h.size as usize - HEADER_BYTES - h.refs as usize * 4;
        let bad = |s: &mut Self, v| Err(Error::Closed(s.close(v)));
        match h.opcode {
            OP_REPLY => {
                let Some(i) = self.pending.iter().position(|c| *c == h.call) else { return bad(self, Violation::Invalid) };
                if body < 2 { return bad(self, Violation::Invalid) }
                self.pending.swap_remove(i);
                Ok(Route::Deliver)
            }
            OP_RESET => Ok(Route::Deliver),
            OP_FAILED => {
                if body < 2 { return bad(self, Violation::Invalid) }
                let reason = u16::from_le_bytes([self.rx[HEADER_BYTES], self.rx[HEADER_BYTES + 1]]);
                match self.find(h.object) {
                    Ok(i) => { self.objects[i].failed = Some(reason); Ok(Route::Deliver) }
                    Err(_) => Ok(Route::Next),
                }
            }
            OP_DESTROY => {
                if self.mine(h.object) || h.object == 0 { return bad(self, Violation::Invalid) }
                if h.object > self.peer_high { return bad(self, Violation::Id) }
                match self.find(h.object) {
                    Ok(i) => { self.objects.remove(i); Ok(Route::Deliver) }
                    Err(_) => Ok(Route::Next),
                }
            }
            op if op >= OP_RESERVED => bad(self, Violation::Invalid),
            _ => {
                let id = h.object;
                if id != 0 {
                    if self.mine(id) { if id >= self.next_id { return bad(self, Violation::Id) } }
                    else if id > self.peer_high { return bad(self, Violation::Id) }
                }
                if h.call != 0 {
                    if self.owed >= self.limits.calls { return bad(self, Violation::Invalid) }
                    self.owed += 1;
                }
                let status = match self.find(id) {
                    Ok(i) => match self.objects[i].failed {
                        Some(r) if !flawed!(self, FailedAcceptsRequests) => STATUS_FAILED.saturating_add(r),
                        _ => return Ok(Route::Deliver),
                    },
                    Err(_) if flawed!(self, DestroyedIsFatal) => return bad(self, Violation::Id),
                    Err(_) => STATUS_GONE,
                };
                // Not delivered, but a call is still owed its answer.
                if h.call != 0 && !flawed!(self, NoGoneAnswer) { self.reply(id, h.call, status, &[], &[])? }
                if h.refs == 0 { return Ok(Route::Next) }
                self.discarding = true;
                Ok(Route::Deliver)
            }
        }
    }

    /// Returns the next thing that happened, if any. A violation ends the
    /// session, and is the only thing here that does. What it returns borrows
    /// this session's buffer, so handle it before asking for the next.
    pub fn next(&mut self) -> Result<Option<Event<'_>>, Error> {
        self.live()?;
        loop {
            if self.rx_done { self.rx.clear(); self.rx_need = 0; self.rx_done = false; }
            self.discarding = false;
            // A message can arrive in parts. What's read of it stays in `rx`.
            if !self.fill().map_err(|v| Error::Closed(self.close(v)))? { return Ok(None) }
            self.rx_done = true;
            let h = Header::decode(&self.rx[..HEADER_BYTES], self.limits.max_message).map_err(|v| Error::Closed(self.close(v)))?;
            if let Route::Deliver = self.route(h)? { break }
        }
        let h = Header::decode(&self.rx[..HEADER_BYTES], self.limits.max_message).map_err(|v| Error::Closed(self.close(v)))?;
        let refs_end = HEADER_BYTES + h.refs as usize * 4;
        let (refs, body) = (&self.rx[HEADER_BYTES..refs_end], &self.rx[refs_end..h.size as usize]);
        Ok(Some(match h.opcode {
            OP_REPLY => Event::Reply { call: h.call, status: u16::from_le_bytes([body[0], body[1]]), refs, body: &body[2..] },
            OP_FAILED => Event::Failed { object: h.object, reason: u16::from_le_bytes([body[0], body[1]]) },
            OP_DESTROY => Event::Destroyed { object: h.object },
            OP_RESET => Event::Reset,
            _ if self.discarding => Event::Release { refs },
            opcode => Event::Request { object: h.object, opcode, class: h.class, call: h.call, refs, body },
        }))
    }

    /// Feeds `h` what this session's future can depend on, and nothing else, so
    /// that a checker can treat sessions that agree here as one state. Left out:
    /// which slot holds an entry, the order of the free list, what a free slot
    /// last held, and `rx` once its message has been handled. A field that's
    /// wrongly left out hides bugs, so every `session-check` run audits this.
    #[cfg(feature = "seeded")]
    pub fn canon<H: core::hash::Hasher>(&self, h: &mut H) where T: core::hash::Hash {
        use core::hash::Hash;
        (&self.ring, self.closed, self.next_id, self.peer_high, self.next_call).hash(h);
        (&self.objects, &self.pending, self.owed, self.free.len()).hash(h);
        (self.queued_reliable, self.queued_coalesced).hash(h);
        if self.flaw != Flaw::CanonForgetsReset { self.reset_due.hash(h) }
        self.order.len().hash(h);
        for i in &self.order { self.slots[*i as usize].hash(h) }
        if self.rx_done { 0u8.hash(h) } else { (1u8, &self.rx, self.rx_need).hash(h) }
    }

    /// Reliable and coalesced entries queued now. A checker's number.
    pub fn depth(&self) -> (u16, u16) { (self.queued_reliable, self.queued_coalesced) }
    /// Free cells the next thing to send needs, whole. 0 if there's nothing.
    pub fn need(&self) -> u32 {
        match self.order.front() {
            Some(&i) => cells(self.slots[i as usize].bytes.len()),
            None => self.reset_due as u32,
        }
    }
    /// Something is queued that the ring had no room for.
    pub fn backlog(&self) -> bool { !self.order.is_empty() || self.reset_due }
}

enum Route { Deliver, Next }

/// CapRefs as they lead a message's body.
pub fn cap_refs(refs: &[u8]) -> impl Iterator<Item = u32> + '_ {
    refs.chunks_exact(4).map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]]))
}
