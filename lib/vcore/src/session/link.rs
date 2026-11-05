//! A session on real capabilities: two pages, two Raisers, an Endpoint for what
//! won't fit in a ring, and the notice that a peer has gone.
use qos::*;
use super::{core::*, deposits::Deposits, wire::*};
use crate::wait::Sleeper;

wire!(struct Open { version: u32, cells: u32 });
wire!(struct Opened { version: u32, cells: u32 });
wire!(struct Slip { op: u32, reference: u32 });

type Page = Memory<ReadOnly, Shared>;

/// How a session starts. Each side funds its own page and gives the other a
/// read-only view of it. The service adds the session's own Endpoint, which is
/// what death is noticed on (CDS 3.5, 6.28).
pub struct OpenSession;
impl Protocol for OpenSession {
    const ID: u64 = 0x5e55_0001;
    type Req = Open; type Rep = Opened;
    type Gives = (Page, Raiser);
    type Gets = (Page, Raiser, Endpoint<Desk>);
}
/// Capabilities in and out of a session (CDS 6.24, 6.25). `Received` because a
/// session doesn't know their types, and a proxy needn't (CDS 6.5).
pub struct Desk;
impl Protocol for Desk {
    const ID: u64 = 0x5e55_0002;
    type Req = Slip; type Rep = Slip;
    type Gives = Option<Received>;
    type Gets = Option<Received>;
}
const OP_DEPOSIT: u32 = 1;
const OP_COLLECT: u32 = 2;
const NO_REF: u32 = 0;
pub const VERSION: u32 = 1;

/// Words for a page holding `cells`. `Link`'s header, then the cells.
fn page_words(cells: u32) -> usize { 64 + cells as usize * (CELL_BYTES / 4) }

/// `qos::Link` as `Cells`. A peer's bad numbers become the one violation.
pub struct OnLink { link: Link<Cell, Cell>, peer: Raiser }
fn ring(r: Refused) -> Violation { let _ = r; Violation::Ring }
impl Cells for OnLink {
    fn capacity(&self) -> u32 { self.link.capacity() }
    fn room(&mut self) -> Result<u32, Violation> { self.link.room().map_err(ring) }
    fn push(&mut self, c: Cell) -> Result<(), Violation> { self.link.send(c, &self.peer).map_err(ring) }
    fn pop(&mut self) -> Result<Option<Cell>, Violation> { self.link.recv(&self.peer).map_err(ring) }
}

/// Why a session couldn't start, or can't go on.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Fail { Refused(Refused), Version, Limits, Quota, Unknown }
impl From<Refused> for Fail { fn from(r: Refused) -> Fail { Fail::Refused(r) } }

/// Keys a WaitSet reports for a session: `base`, `base + 1` and so on.
pub const KEY_RING: u64 = 0;
pub const KEY_DESK: u64 = 1;
pub const KEY_PEER: u64 = 2;

fn arm(s: &mut Session<OnLink>) -> Result<bool, Error> {
    let need = s.need();
    let link = &mut s.ring().link;
    let data = link.sleep_on_data().map_err(|_| Error::Closed(Violation::Ring))?;
    let room = need == 0 || link.sleep_on_room(need).map_err(|_| Error::Closed(Violation::Ring))?;
    if !(data && room) { link.awake() }
    Ok(data && room)
}

/// A client's end. Runs on whichever thread owns it: there is no hidden thread
/// and no global state (CDS 6.2).
pub struct Client {
    pub session: Session<OnLink>,
    wake: Signal,
    desk: Endpoint<Desk>,
    _page: Memory<Full, Shared>,
}
impl Client {
    pub fn connect<R>(own: &Own<R>, service: &Endpoint<OpenSession>, cells: u32, limits: Limits) -> Result<Client, Fail> {
        let page = own.shared(page_words(cells))?;
        let wake = own.signal()?;
        let gift = (page.attenuate()?, wake.raiser()?);
        let (opened, (theirs, peer, desk)) = service.call(Open { version: VERSION, cells }, gift).map_err(|f| Fail::Refused(f.why))?;
        if opened.version != VERSION { return Err(Fail::Version) }
        if opened.cells != cells { return Err(Fail::Limits) }
        let link = Link::open(page.map_mine()?, theirs.map_theirs()?, cells, cells)?;
        let session = Session::new(Side::Client, limits, OnLink { link, peer }).ok_or(Fail::Limits)?;
        Ok(Client { session, wake, desk, _page: page })
    }
    /// Watches everything this session needs, in `set`. Hold what comes back.
    pub fn watch(&self, set: &WaitSet, base: u64) -> Result<(Watch, Watch), Refused> {
        Ok((set.watch(&self.wake, base + KEY_RING)?, set.watch(&self.desk.served(), base + KEY_PEER)?))
    }
    /// Deposits a capability, and returns the CapRef for a message. The call
    /// returns first, so the message that follows needs no other ordering.
    /// A refusal hands the capability back if it can still be had.
    pub fn deposit(&self, cap: Received) -> Result<u32, (Fail, Option<Received>)> {
        match self.desk.call(Slip { op: OP_DEPOSIT, reference: NO_REF }, Some(cap)) {
            Ok((slip, _)) if slip.reference != NO_REF => Ok(slip.reference),
            Ok((_, back)) => Err((Fail::Quota, back)),
            Err(f) => Err((Fail::Refused(f.why), f.gift.flatten())),
        }
    }
    /// Collects what the service named in a message.
    pub fn collect(&self, reference: u32) -> Result<Received, Fail> {
        let (_, cap) = self.desk.call(Slip { op: OP_COLLECT, reference }, None).map_err(|f| Fail::Refused(f.why))?;
        cap.ok_or(Fail::Unknown)
    }
    /// True if it's safe to `wait`, and then `awake` follows the wait. False
    /// means there's something to read or send now.
    pub fn arm(&mut self) -> Result<bool, Error> { arm(&mut self.session) }
    pub fn awake(&mut self) { self.session.ring().link.awake() }
}

/// A service's end.
pub struct Service {
    pub session: Session<OnLink>,
    pub deposits: Deposits<Received>,
    /// Who the kernel says opened this. Bound once, here (CDS 3.6).
    pub badge: u64,
    wake: Signal,
    desk: Server<Desk>,
    _page: Memory<Full, Shared>,
}
impl Service {
    /// Answers an open. Every failure is answered too: a client can't wedge
    /// a service by asking badly.
    pub fn accept<R>(own: &Own<R>, call: Incoming<OpenSession>, limits: Limits, deposits: usize, life: u64) -> Result<Service, Fail> {
        let Incoming { req, gift, reply, badge } = call;
        let (theirs, peer) = gift?;
        if req.version != VERSION { return Err(Fail::Version) }
        let cells = req.cells;
        if !cells.is_power_of_two() || cells > 1 << 16 { return Err(Fail::Limits) }
        let page = own.shared(page_words(cells))?;
        let wake = own.signal()?;
        // The session's own Endpoint, badged as its opener was (CDS 6.28). It's
        // the only client capability, so its closing is the client's death.
        let (unbadged, desk) = own.endpoint::<Desk>()?;
        let to_client = desk.badged(badge)?;
        drop(unbadged);
        let link = Link::open(page.map_mine()?, theirs.map_theirs()?, cells, cells)?;
        let session = Session::new(Side::Service, limits, OnLink { link, peer }).ok_or(Fail::Limits)?;
        let deposits = Deposits::new(deposits, life).ok_or(Fail::Quota)?;
        reply.send(Opened { version: VERSION, cells }, (page.attenuate()?, wake.raiser()?, to_client)).map_err(|(r, _)| Fail::Refused(r))?;
        Ok(Service { session, deposits, badge, wake, desk, _page: page })
    }
    pub fn watch(&self, set: &WaitSet, base: u64) -> Result<(Watch, Watch, Watch), Refused> {
        Ok((set.watch(&self.wake, base + KEY_RING)?, set.watch(&self.desk, base + KEY_DESK)?, set.watch(&self.desk.senders(), base + KEY_PEER)?))
    }
    /// Answers every call at the desk, and never blocks, so call it on
    /// `KEY_DESK`. A caller that has died isn't a failure here: `KEY_PEER` says so.
    /// A service never calls a client (CDS 6.25): this is the only direction.
    pub fn serve_desk(&mut self, now: u64) -> Result<(), Fail> {
        while let Some(call) = self.desk.try_recv()? {
            match self.answer(call, now) {
                Err(Fail::Refused(Refused::Gone)) | Ok(()) => {}
                e => return e,
            }
        }
        Ok(())
    }
    fn answer(&mut self, call: Incoming<Desk>, now: u64) -> Result<(), Fail> {
        let gift = call.gift.unwrap_or(None);
        match call.req.op {
            OP_DEPOSIT => {
                // What can't be held goes back: a deposit moves a capability,
                // and the client may have no other.
                let (reference, back) = match gift.map(|cap| self.deposits.put(cap, now)) {
                    Some(Ok(reference)) => (reference, None),
                    Some(Err(cap)) => (NO_REF, Some(cap)),
                    None => (NO_REF, None),
                };
                call.reply.send(Slip { op: OP_DEPOSIT, reference }, back).map_err(|(r, _)| Fail::Refused(r))
            }
            OP_COLLECT => {
                let cap = self.deposits.take(call.req.reference);
                call.reply.send(Slip { op: OP_COLLECT, reference: call.req.reference }, cap).map_err(|(r, _)| Fail::Refused(r))
            }
            _ => call.reply.send(Slip { op: 0, reference: NO_REF }, None).map_err(|(r, _)| Fail::Refused(r)),
        }
    }
    pub fn arm(&mut self) -> Result<bool, Error> { arm(&mut self.session) }
    pub fn awake(&mut self) { self.session.ring().link.awake() }
}

// A session that can't arm has something to do, or something wrong. Either way
// its owner hears `Event::Session`, and `next` or `flush` says which.
impl Sleeper for Client {
    fn may_sleep(&mut self) -> bool { self.arm().unwrap_or(false) }
    fn woke(&mut self) { self.awake() }
}
impl Sleeper for Service {
    fn may_sleep(&mut self) -> bool { self.arm().unwrap_or(false) }
    fn woke(&mut self) { self.awake() }
}
