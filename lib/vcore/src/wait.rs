//! The one wait (C.12): Signals, sessions, timers, cross-thread wakes, notes and
//! whatever else a WaitSet can watch, with an absolute deadline.
//!
//! Nothing here calls the program back. `Loop::next` returns what happened, at
//! the point the program asked (C.13). There is no main thread and no global
//! state: any thread may run a `Loop`, and a program may run several.
//!
//! Each `Loop` works in turns. A turn looks once at the clock and the kernel, and
//! delivers what it found before looking again. That's why nothing can starve:
//! a source raised without pause can't hold off a timer, and a timer that keeps
//! setting itself can't hold off a source.
//!
//! Everything is allocated in `new`.
use alloc::vec::Vec;
use qos::*;

/// How long `next` may take.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Mode {
    /// Doesn't sleep.
    Poll,
    /// Sleeps until there's something to return.
    Wait,
    /// Sleeps until there's something to return, or this passes.
    WaitUntil(Instant),
}

/// What happened.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Event<'a> {
    /// A watched source, with the key it was watched under. A wake is an edge:
    /// for calls on a `Server`, take with `try_recv` until `None`.
    Ready { key: u64, why: Why },
    /// A timer's deadline passed, with the key it was set under.
    Timer { key: u64 },
    /// A `Waker` was used, once or many times.
    Woken,
    /// A note (R.11). It's gone at the next `next`.
    Note(&'a str),
    /// This entry of `sleepers` has something to do now.
    Session(usize),
}

/// What has to be told before this thread sleeps and after it wakes, because
/// the peer only raises a side that said it was asleep. A session is one.
pub trait Sleeper {
    /// True if sleeping is safe, in which case `woke` follows the sleep.
    fn may_sleep(&mut self) -> bool;
    fn woke(&mut self);
}

/// Keys at or above this are `Loop`'s own.
pub const RESERVED: u64 = u64::MAX - 1;
const KEY_NOTE: u64 = RESERVED;
const KEY_WAKE: u64 = RESERVED + 1;
const BATCH: usize = 16;

/// A set timer, to cancel it by. Never reused.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct Timer(u64);

#[derive(Clone, Copy)]
struct Entry { at: u64, latest: u64, key: u64, id: u64 }

/// A program's timers, in its own memory: the kernel has only `wait`'s deadline.
/// Few and short-lived, so a sorted list, soonest last. Equal deadlines fire in
/// the order they were set.
pub struct Timers { list: Vec<Entry>, next: u64 }
impl Timers {
    /// `None` if there's no memory.
    pub fn new(capacity: usize) -> Option<Timers> {
        let mut list = Vec::new();
        list.try_reserve_exact(capacity).ok()?;
        Some(Timers { list, next: 0 })
    }
    /// Fires no sooner than `at`, and as near as can be to no later than `leeway`
    /// nanoseconds after it (C.14). `Busy` when all the capacity is in use.
    pub fn set(&mut self, at: Instant, leeway: u64, key: u64) -> Result<Timer, Refused> {
        if self.list.len() == self.list.capacity() { return Err(Refused::Busy) }
        let id = self.next;
        self.next += 1;
        let i = self.list.partition_point(|e| e.at > at.0);
        self.list.insert(i, Entry { at: at.0, latest: at.0.saturating_add(leeway), key, id });
        Ok(Timer(id))
    }
    /// False if it had fired, or was cancelled.
    pub fn cancel(&mut self, t: Timer) -> bool {
        let Some(i) = self.list.iter().position(|e| e.id == t.0) else { return false };
        self.list.remove(i);
        true
    }
    /// How many are due at `now`.
    pub fn due(&self, now: Instant) -> usize { self.list.len() - self.list.partition_point(|e| e.at > now.0) }
    /// Takes the soonest, if it's due at `now`.
    pub fn take(&mut self, now: Instant) -> Option<u64> {
        if self.list.last()?.at > now.0 { return None }
        self.list.pop().map(|e| e.key)
    }
    /// When to be awake by. A timer with leeway can wait for a later one's
    /// moment, so this is what makes them fire together.
    pub fn wake_by(&self) -> Option<Instant> { self.list.iter().map(|e| e.latest).min().map(Instant) }
    pub fn len(&self) -> usize { self.list.len() }
    pub fn is_empty(&self) -> bool { self.list.is_empty() }
}

/// The most a note can say.
pub const NOTE_BYTES: usize = 64;
/// How many notes can wait unread.
pub const NOTE_CELLS: u32 = 8;
const NOTE_VERSION: u32 = 1;
wire!(struct NoteText { len: u32, unused: u32, text: [u64; 8] });
wire!(struct NoteAsk { version: u32 });
wire!(struct NoteTerms { version: u32 });

type MyPage = Memory<Full, Shared>;
type PeerPage = Memory<ReadOnly, Shared>;
/// How a domain gets its notes, once, from its parent. The child calls, because
/// a child waiting on its parent harms nobody. After this nothing ever blocks:
/// a note goes one way, on a `Link`, so a domain that never reaches its loop
/// holds up nobody, and a text window posting `interrupt` is not a service
/// calling a client (V-22, CDS 6.25).
///
/// The parent pays for both pages. It gives the child's away and keeps a
/// read-only view, because each side of a `Link` writes only its own.
pub struct OpenNotes;
impl Protocol for OpenNotes {
    const ID: u64 = 0x5e55_0003;
    type Req = NoteAsk; type Rep = NoteTerms;
    type Gives = Raiser;
    type Gets = (MyPage, PeerPage);
}
/// `Link`'s header, then `cells` of `size` bytes.
fn words(cells: u32, size: usize) -> usize { 64 + (cells as usize * size).div_ceil(4) }

/// What happened to a note.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Posted {
    Sent,
    /// The same note is already waiting unread, so this one is that one.
    Coalesced,
}

/// A parent's end of one child's notes. It never blocks.
pub struct NoteSender {
    link: Link<NoteText, u32>,
    peer: Raiser,
    /// What was sent, to tell if it's still unread. Slot `n % NOTE_CELLS`.
    sent: [NoteText; NOTE_CELLS as usize],
    count: u32,
    _pages: (MyPage, PeerPage),
}
impl NoteSender {
    /// Answers `OpenNotes`. Everything comes from `own`'s budget.
    pub fn accept<R>(own: &Own<R>, call: Incoming<OpenNotes>) -> Result<NoteSender, Refused> {
        let Incoming { req, gift, reply, .. } = call;
        let peer = gift?;
        if req.version != NOTE_VERSION { return Err(Refused::Mismatch) }
        let mine = own.shared(words(NOTE_CELLS, size_of::<NoteText>()))?;
        let child = own.shared(words(1, size_of::<u32>()))?;
        let theirs = child.attenuate()?;
        let link = Link::open(mine.map_mine()?, theirs.map_theirs()?, NOTE_CELLS, 1)?;
        reply.send(NoteTerms { version: NOTE_VERSION }, (child, mine.attenuate()?)).map_err(|(r, _)| r)?;
        let blank = NoteText { len: 0, unused: 0, text: [0; 8] };
        Ok(NoteSender { link, peer, sent: [blank; NOTE_CELLS as usize], count: 0, _pages: (mine, theirs) })
    }
    /// Posts a note, and returns at once. `Busy` means that many different notes
    /// are unread, and the domain isn't reading: what follows is the parent's to
    /// decide, and it's the one that can end it. `Corrupt` is a child lying.
    pub fn post(&mut self, note: &str) -> Result<Posted, Refused> {
        let b = note.as_bytes();
        if b.len() > NOTE_BYTES { return Err(Refused::OutOfRange) }
        let mut text = [0u64; 8];
        for (w, c) in text.iter_mut().zip(b.chunks(8)) {
            let mut x = [0u8; 8];
            x[..c.len()].copy_from_slice(c);
            *w = u64::from_le_bytes(x);
        }
        let unread = NOTE_CELLS - self.link.room()?;
        let waiting = |i: u32| self.sent[(self.count.wrapping_sub(i + 1) % NOTE_CELLS) as usize];
        if (0..unread).any(|i| { let n = waiting(i); n.len == b.len() as u32 && n.text == text }) { return Ok(Posted::Coalesced) }
        let cell = NoteText { len: b.len() as u32, unused: 0, text };
        self.link.send(cell, &self.peer)?;
        self.sent[(self.count % NOTE_CELLS) as usize] = cell;
        self.count = self.count.wrapping_add(1);
        Ok(Posted::Sent)
    }
}

/// A child's end, inside its `Loop`.
struct NoteReader { link: Link<u32, NoteText>, _pages: (MyPage, PeerPage), _watch: Watch, _wake: Signal, me: Raiser }

/// Wakes a `Loop` from any thread of its domain. Wakes coalesce, so what they
/// mean goes elsewhere, in a queue the woken thread then looks at.
pub struct Waker(Raiser);
impl Waker { pub fn wake(&self) { self.0.raise() } }

enum Got { Ready(u64, Why), Timer(u64), Woken, Note(usize), Session(usize) }

/// See the module's comment.
pub struct Loop {
    // Before `set`, so that they leave it first.
    _wake_watch: Watch,
    notes: Option<NoteReader>,
    wake: Signal,
    set: WaitSet,
    clock: Clock,
    timers: Timers,
    batch: [Ready; BATCH],
    at: usize,
    filled: usize,
    /// When this turn looked, and how many timers it owes.
    turn: Instant,
    due: usize,
    note: [u8; NOTE_BYTES],
    /// Which sleeper to ask first, so a busy one can't hide the rest.
    first: usize,
}

impl Loop {
    /// Room for `sources` watches and `timers` timers, paid for here.
    pub fn new<R>(own: &Own<R>, clock: Clock, sources: u32, timers: usize) -> Result<Loop, Refused> {
        let set = own.wait_set(sources.saturating_add(2))?;
        let wake = own.signal()?;
        let watch = set.watch(&wake, KEY_WAKE)?;
        Ok(Loop { _wake_watch: watch, notes: None, wake, set, clock, timers: Timers::new(timers).ok_or(Refused::Busy)?,
                  batch: [Ready::NONE; BATCH], at: 0, filled: 0, turn: Instant(0), due: 0,
                  note: [0; NOTE_BYTES], first: 0 })
    }
    pub fn now(&self) -> Instant { self.clock.now() }
    /// Hold what comes back. Leaving a set takes any queued wake with it.
    pub fn watch(&self, s: &impl Source, key: u64) -> Result<Watch, Refused> {
        if key >= RESERVED { return Err(Refused::OutOfRange) }
        self.set.watch(s, key)
    }
    /// For what watches itself, as a session does. Keep below `RESERVED`.
    pub fn set(&self) -> &WaitSet { &self.set }
    pub fn waker(&self) -> Result<Waker, Refused> { Ok(Waker(self.wake.raiser()?)) }
    /// Asks the parent for this domain's notes, which arrive as `Event::Note`.
    /// Blocks until it answers, so do this at the start. `own` pays for the wake.
    pub fn notes<R>(&mut self, own: &Own<R>, parent: &Endpoint<OpenNotes>) -> Result<(), Refused> {
        let wake = own.signal()?;
        let (terms, (mine, theirs)) = parent.call(NoteAsk { version: NOTE_VERSION }, wake.raiser()?).map_err(|f| f.why)?;
        if terms.version != NOTE_VERSION { return Err(Refused::Mismatch) }
        let link = Link::open(mine.map_mine()?, theirs.map_theirs()?, 1, NOTE_CELLS)?;
        let watch = self.set.watch(&wake, KEY_NOTE)?;
        let me = wake.raiser()?;
        self.notes = Some(NoteReader { link, _pages: (mine, theirs), _watch: watch, _wake: wake, me });
        Ok(())
    }
    pub fn timers(&mut self) -> &mut Timers { &mut self.timers }

    /// What happened next. `None` is `Poll` with nothing to report, or
    /// `WaitUntil`'s moment passing. `sleepers` are the sessions this thread
    /// looks after, and it can be different each time.
    pub fn next<'a>(&'a mut self, mode: Mode, sleepers: &mut [&mut dyn Sleeper]) -> Option<Event<'a>> {
        Some(match self.step(mode, sleepers)? {
            Got::Ready(key, why) => Event::Ready { key, why },
            Got::Timer(key) => Event::Timer { key },
            Got::Woken => Event::Woken,
            Got::Note(n) => Event::Note(core::str::from_utf8(&self.note[..n]).unwrap_or("")),
            Got::Session(i) => Event::Session(i),
        })
    }

    fn step(&mut self, mode: Mode, sleepers: &mut [&mut dyn Sleeper]) -> Option<Got> {
        loop {
            // What this turn found, first.
            while self.at < self.filled {
                let r = self.batch[self.at];
                self.at += 1;
                match r.key {
                    KEY_WAKE => return Some(Got::Woken),
                    // The ring is looked at every turn, so this only ended a sleep.
                    KEY_NOTE => {}
                    key => return Some(Got::Ready(key, r.why())),
                }
            }
            while self.due > 0 {
                self.due -= 1;
                // Less is due than was if the program cancelled one.
                if let Some(key) = self.timers.take(self.turn) { return Some(Got::Timer(key)) }
            }
            // A new turn. One note a turn: a sender can't crowd out the rest.
            self.turn = self.clock.now();
            self.due = self.timers.due(self.turn);
            self.at = 0;
            self.filled = self.set.wait(Some(Instant(0)), &mut self.batch);
            match self.take_note() {
                Some(Some(n)) => return Some(Got::Note(n)),
                Some(None) => continue,
                None => {}
            }
            if self.filled > 0 || self.due > 0 { continue }

            let deadline = match mode {
                Mode::Poll => return None,
                Mode::Wait => None,
                Mode::WaitUntil(d) if self.turn >= d => return None,
                Mode::WaitUntil(d) => Some(d),
            };
            // Like a session, the sender raises only a side that said it's
            // asleep, so say so, and look once more.
            if !self.arm_notes() { continue }
            if let Some(i) = self.arm(sleepers) {
                self.awake_notes();
                return Some(Got::Session(i));
            }
            let until = match (deadline, self.timers.wake_by()) {
                (Some(a), Some(b)) => Some(a.min(b)),
                (a, b) => a.or(b),
            };
            self.filled = self.set.wait(until, &mut self.batch);
            self.awake_notes();
            for s in sleepers.iter_mut() { s.woke() }
        }
    }

    /// Tells every sleeper. If one has work, the ones already told are woken.
    fn arm(&mut self, sleepers: &mut [&mut dyn Sleeper]) -> Option<usize> {
        let n = sleepers.len();
        for k in 0..n {
            let i = (self.first + k) % n;
            if sleepers[i].may_sleep() { continue }
            for j in 0..k { sleepers[(self.first + j) % n].woke() }
            self.first = (i + 1) % n;
            return Some(i);
        }
        None
    }

    /// False if a note arrived. A parent that lies about its ring is one that
    /// can kill this domain anyway, so all that's lost is its notes.
    fn arm_notes(&mut self) -> bool {
        let Some(n) = self.notes.as_mut() else { return true };
        match n.link.sleep_on_data() {
            Ok(safe) => { if !safe { n.link.awake() } safe }
            Err(_) => { self.notes = None; true }
        }
    }
    fn awake_notes(&mut self) { if let Some(n) = self.notes.as_mut() { n.link.awake() } }

    /// `None` when there's nothing to read. `Some(None)` was a note that made no
    /// sense, and is dropped. The peer's bytes, so nothing is assumed.
    fn take_note(&mut self) -> Option<Option<usize>> {
        let n = self.notes.as_mut()?;
        let cell = match n.link.recv(&n.me) {
            Ok(c) => c?,
            Err(_) => { self.notes = None; return None }
        };
        let len = cell.len as usize;
        let mut out = [0u8; NOTE_BYTES];
        for (c, w) in out.chunks_mut(8).zip(cell.text) { c.copy_from_slice(&w.to_le_bytes()) }
        if len > NOTE_BYTES || core::str::from_utf8(&out[..len]).is_err() { return Some(None) }
        self.note = out;
        Some(Some(len))
    }
}
