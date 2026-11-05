//! What the kernel builds at boot: domains, supplies, instances and grants.
//!
//! `machc` writes this as plain `static` data, so nothing parses it, and a chip's
//! manifest is linked into its kernel. There is no root task deciding the static
//! fabric at run time (kernel/04).
//!
//! `validate` doesn't trust `machc`. It's a second statement of the rules, on the
//! finished tables, in code the kernel can run. It needs no heap.
#![no_std]
#![forbid(unsafe_code)]

/// Domains are parents first, so one pass builds them.
#[derive(Clone, Copy, Debug)]
pub struct Domain {
    pub name: &'static str,
    pub parent: Option<u16>,
    /// What it has to spend once built. A child's isn't part of its parent's.
    pub budget: u32,
    /// `None` is an image that doesn't exist yet.
    pub image: Option<&'static str>,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Kind { Power, Clock, Reset }

#[derive(Clone, Copy, Debug)]
pub struct Supply {
    pub name: &'static str,
    pub kind: Kind,
    /// The domain that serves it. `None` is the root of the graph.
    pub by: Option<u16>,
    pub under: &'static [u16],
    /// The instances its provider reaches it through.
    pub through: &'static [u16],
}

#[derive(Clone, Copy, Debug)]
pub struct Instance {
    pub name: &'static str,
    /// `None` belongs to the kernel, as a translator does.
    pub domain: Option<u16>,
    pub base: u64,
    /// 0 has no registers of its own to map.
    pub size: u64,
    pub needs: &'static [u16],
    /// GIC SPI numbers.
    pub lines: &'static [u32],
    /// On `via`.
    pub streams: &'static [u32],
    pub via: Option<u16>,
    pub translator: bool,
    /// Worked out by `machc`, and checked again here.
    pub confined: bool,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum What {
    Own { spawn: bool },
    /// A supply port on this instance.
    Port(u16),
    Memory { words: u64 },
    Buffer { words: u64, va: u64 },
    Ring { entries: u64, va: u64 },
    /// A client capability to this endpoint.
    Client(u16),
    /// The one server end of this endpoint.
    Server(u16),
    /// Firmware, for this function alone.
    Trap { function: u32 },
    /// Something found at run time, of this class.
    Window { va: u64 },
    Received(u16),
    /// The right to kill this domain.
    Child(u16),
}

/// What goes in one slot of one domain. `Grants::take` is generated from the
/// same list, which is what makes its slot numbers true.
#[derive(Clone, Copy, Debug)]
pub struct Grant { pub domain: u16, pub slot: u32, pub what: What }

/// A kernel Endpoint. Who holds its ends is in the grants.
#[derive(Clone, Copy, Debug)]
pub struct Endpoint { pub name: &'static str, pub protocol: u64 }

#[derive(Clone, Copy, Debug)]
pub struct Manifest {
    pub chip: &'static str,
    pub domains: &'static [Domain],
    pub supplies: &'static [Supply],
    pub instances: &'static [Instance],
    pub endpoints: &'static [Endpoint],
    pub grants: &'static [Grant],
}

/// The first thing wrong, naming which row of which table.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Bad {
    NoRoot,
    TwoRoots(usize),
    ParentAfterChild(usize),
    TooDeep(usize),
    /// A number that points outside its table.
    Dangling(&'static str, usize),
    /// A domain with a budget and no `Own` to spend it with.
    BudgetUnusable(usize),
    /// A parent that couldn't restart a child it killed.
    ParentCantSpawn(usize),
    /// A domain's parent doesn't hold its `Child`, or someone else does.
    ChildMisplaced(usize),
    SlotTwice(usize),
    PortInWrongDomain(usize),
    /// Two domains in one page, or two windows on one range.
    WindowsMeet(usize, usize),
    LineTwice(u32),
    StreamTwice(u32),
    /// Says confined with no translator, or the reverse.
    ConfinedWrong(usize),
    SupplyCycle(usize),
    SupplyNoRoot(usize),
    /// An endpoint nobody answers: a call to it would wait for ever.
    NoServer(usize),
    TwoServers(usize),
    /// An endpoint nobody calls.
    NoClient(usize),
    /// A domain holding both ends of one endpoint. A call blocks, so it would wait
    /// for itself.
    CallsItself(usize),
    /// Calls that go round, through this domain. Each is waiting for the next, so
    /// nothing can answer. It also keeps a service from calling a client (CDS 6.25).
    CallCycle(usize),
    /// Function 0, or one function held twice.
    Trap(usize),
    TooManyDomains,
}

pub const MAX_DEPTH: usize = 8;
/// So that who can reach whom is a word per domain, with no heap.
pub const MAX_DOMAINS: usize = 64;
const PAGE: u64 = 4096;

impl Manifest {
    pub fn validate(&self) -> Result<(), Bad> {
        self.check_domains()?;
        self.check_supplies()?;
        self.check_instances()?;
        self.check_grants()?;
        self.check_calls()
    }

    fn check_calls(&self) -> Result<(), Bad> {
        if self.domains.len() > MAX_DOMAINS { return Err(Bad::TooManyDomains) }
        let g = self.grants;
        let mut reach = [0u64; MAX_DOMAINS];
        for (i, _) in self.endpoints.iter().enumerate() {
            let e = i as u16;
            let mut servers = g.iter().filter(|x| x.what == What::Server(e));
            let Some(server) = servers.next() else { return Err(Bad::NoServer(i)) };
            if servers.next().is_some() { return Err(Bad::TwoServers(i)) }
            let mut clients = 0;
            for c in g.iter().filter(|x| x.what == What::Client(e)) {
                if c.domain == server.domain { return Err(Bad::CallsItself(i)) }
                reach[c.domain as usize] |= 1 << server.domain;
                clients += 1;
            }
            if clients == 0 { return Err(Bad::NoClient(i)) }
        }
        // Who each can end up waiting on: closed under "and whoever they call".
        for k in 0..self.domains.len() {
            let via = reach[k];
            for r in reach.iter_mut().take(self.domains.len()) {
                if *r & (1 << k) != 0 { *r |= via }
            }
        }
        for (d, r) in reach.iter().enumerate().take(self.domains.len()) {
            if r & (1 << d) != 0 { return Err(Bad::CallCycle(d)) }
        }
        for (i, x) in g.iter().enumerate() {
            let What::Trap { function } = x.what else { continue };
            if function == 0 || g[..i].iter().any(|y| y.what == x.what) { return Err(Bad::Trap(i)) }
        }
        Ok(())
    }

    fn check_domains(&self) -> Result<(), Bad> {
        let d = self.domains;
        if d.first().is_none_or(|r| r.parent.is_some()) { return Err(Bad::NoRoot) }
        for (i, x) in d.iter().enumerate().skip(1) {
            let Some(p) = x.parent else { return Err(Bad::TwoRoots(i)) };
            if p as usize >= i { return Err(Bad::ParentAfterChild(i)) }
            let (mut at, mut depth) = (p as usize, 1);
            while let Some(up) = d[at].parent { at = up as usize; depth += 1 }
            if depth > MAX_DEPTH { return Err(Bad::TooDeep(i)) }
        }
        Ok(())
    }

    fn check_supplies(&self) -> Result<(), Bad> {
        let s = self.supplies;
        for (i, x) in s.iter().enumerate() {
            if x.by.is_some_and(|b| b as usize >= self.domains.len()) { return Err(Bad::Dangling("supply by", i)) }
            if x.under.iter().any(|u| *u as usize >= s.len()) { return Err(Bad::Dangling("supply under", i)) }
            if x.through.iter().any(|t| *t as usize >= self.instances.len()) { return Err(Bad::Dangling("supply through", i)) }
            // Each step of a walk that takes longer than the table has gone round.
            if self.supply_depth(i, 0)? == 0 && x.by.is_some() { return Err(Bad::SupplyNoRoot(i)) }
        }
        Ok(())
    }
    /// How far down the deepest path from here goes, through what's above it and
    /// through what its provider's path needs. 0 is a supply resting on nothing.
    fn supply_depth(&self, i: usize, steps: usize) -> Result<usize, Bad> {
        if steps > self.supplies.len() { return Err(Bad::SupplyCycle(i)) }
        let x = &self.supplies[i];
        if x.by.is_none() { return Ok(1) }
        let mut deepest = 0;
        for u in x.under { deepest = deepest.max(self.supply_depth(*u as usize, steps + 1)?) }
        for t in x.through {
            for n in self.instances[*t as usize].needs {
                if *n as usize >= self.supplies.len() { return Err(Bad::Dangling("instance needs", *t as usize)) }
                deepest = deepest.max(self.supply_depth(*n as usize, steps + 1)?);
            }
        }
        Ok(if deepest == 0 { 0 } else { deepest + 1 })
    }

    fn check_instances(&self) -> Result<(), Bad> {
        let t = self.instances;
        for (i, x) in t.iter().enumerate() {
            if x.domain.is_some_and(|d| d as usize >= self.domains.len()) { return Err(Bad::Dangling("instance domain", i)) }
            if x.needs.iter().any(|n| *n as usize >= self.supplies.len()) { return Err(Bad::Dangling("instance needs", i)) }
            if x.via.is_some_and(|v| v as usize >= t.len()) { return Err(Bad::Dangling("instance via", i)) }
            let through = x.via.is_some_and(|v| t[v as usize].translator);
            if x.confined && !through { return Err(Bad::ConfinedWrong(i)) }
            for l in x.lines {
                if t[..i].iter().any(|y| y.lines.contains(l)) || x.lines.iter().filter(|m| *m == l).count() > 1 { return Err(Bad::LineTwice(*l)) }
            }
            for s in x.streams {
                if t[..i].iter().any(|y| y.via == x.via && y.streams.contains(s)) || x.streams.iter().filter(|m| *m == s).count() > 1 {
                    return Err(Bad::StreamTwice(*s))
                }
            }
            if x.size == 0 { continue }
            for (j, y) in t[..i].iter().enumerate() {
                if y.size == 0 { continue }
                if x.base < y.base + y.size && y.base < x.base + x.size { return Err(Bad::WindowsMeet(j, i)) }
                let (a, b) = (x.base / PAGE, (x.base + x.size - 1) / PAGE);
                let (c, e) = (y.base / PAGE, (y.base + y.size - 1) / PAGE);
                if a <= e && c <= b && x.domain != y.domain { return Err(Bad::WindowsMeet(j, i)) }
            }
        }
        Ok(())
    }

    fn check_grants(&self) -> Result<(), Bad> {
        let g = self.grants;
        let holds = |d: usize, f: &dyn Fn(&What) -> bool| g.iter().any(|x| x.domain as usize == d && f(&x.what));
        for (i, x) in g.iter().enumerate() {
            if x.domain as usize >= self.domains.len() { return Err(Bad::Dangling("grant domain", i)) }
            if g[..i].iter().any(|y| y.domain == x.domain && y.slot == x.slot) { return Err(Bad::SlotTwice(i)) }
            match x.what {
                What::Port(p) | What::Received(p) if p as usize >= self.instances.len() => return Err(Bad::Dangling("grant instance", i)),
                What::Port(p) if self.instances[p as usize].domain != Some(x.domain) => return Err(Bad::PortInWrongDomain(i)),
                What::Client(e) | What::Server(e) if e as usize >= self.endpoints.len() => return Err(Bad::Dangling("grant endpoint", i)),
                What::Child(c) if c as usize >= self.domains.len() => return Err(Bad::Dangling("grant child", i)),
                What::Child(c) if self.domains[c as usize].parent != Some(x.domain) => return Err(Bad::ChildMisplaced(i)),
                _ => {}
            }
        }
        for (i, d) in self.domains.iter().enumerate() {
            if d.budget > 0 && !holds(i, &|w| matches!(w, What::Own { .. })) { return Err(Bad::BudgetUnusable(i)) }
            let Some(p) = d.parent else { continue };
            if !holds(p as usize, &|w| *w == What::Child(i as u16)) { return Err(Bad::ChildMisplaced(i)) }
            if !holds(p as usize, &|w| *w == What::Own { spawn: true }) { return Err(Bad::ParentCantSpawn(i)) }
        }
        Ok(())
    }

    /// The images the boot image has to supply, a name for each domain that has one.
    pub fn images(&self) -> impl Iterator<Item = &'static str> { self.domains.iter().filter_map(|d| d.image) }

    /// Everything the domains may make, all told. The kernel has no heap, so this
    /// is the object memory it sets aside.
    pub fn total_budget(&self) -> u64 { self.domains.iter().map(|d| d.budget as u64).sum() }
}
