//! Domains made at run time, the budgets they spend, and how they end.
//!
//! There is no kernel heap and no thirteenth object: a Domain holds its own
//! budget, a child's budget is moved out of its parent's, and kernel objects
//! are paid for from the budget of whoever makes them.
//!
//! Something can outlive its domain, as memory lent to an unconfined Master
//! does. That is a pin. Its charge moves up when a domain goes, so it always
//! rests on a domain that exists, and the root never goes.

pub const DOMAINS: usize = 4;
pub const PINS: usize = 2;
pub const ROOT: u8 = 0;

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub enum Life { Free, Alive, Dying }

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub struct Domain {
    pub life: Life,
    pub parent: u8,
    /// Bumped when the slot is reused, so an old capability can't name the
    /// new occupant.
    pub generation: u8,
    pub budget: u8,
    /// Kernel objects it has made, and owns.
    pub objects: u8,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum No { Budget, Dead, Stale, NotParent, Exhausted, Nothing }

/// A domain capability: the slot, and which occupant of it was meant.
#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub struct Cap { pub slot: u8, pub generation: u8 }

/// A safeguard removed on purpose. The checker must catch each one.
#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub enum Flaw {
    None,
    /// A child's budget isn't taken from its parent's.
    FreeChild,
    /// Killing a domain leaves its children running.
    KillSkipsChildren,
    /// A pin's units come back at death, though the Master still has them.
    RefundPinAtDeath,
    /// A pin's charge is dropped with its domain, and never comes back.
    ChargeDiesWithDomain,
    /// A dying domain can still make things.
    CreateWhileDying,
    /// A capability names a slot, whoever is in it now.
    NoGeneration,
    /// An unpin refunds its domain, and the charge is left on the parent too.
    UnpinKeepsCharge,
    /// Anyone holding a capability to a domain can kill, not just the parent.
    AnyoneKills,
}

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub struct Table {
    pub domains: [Domain; DOMAINS],
    /// The domain charged for each pin, if the pin is in use.
    pub pins: [Option<u8>; PINS],
    pub flaw: Flaw,
}

const EMPTY: Domain = Domain { life: Life::Free, parent: ROOT, generation: 0, budget: 0, objects: 0 };

impl Table {
    pub fn new(total: u8, flaw: Flaw) -> Self {
        let mut domains = [EMPTY; DOMAINS];
        domains[ROOT as usize] = Domain { life: Life::Alive, budget: total, ..EMPTY };
        Table { domains, pins: [None; PINS], flaw }
    }

    /// A domain under a dying ancestor is doomed even if teardown hasn't
    /// reached it, and must not make anything: otherwise a child could make
    /// children faster than the kernel tears them down, and a kill would
    /// never finish. The walk is bounded by the tree's depth.
    fn can_make(&self, d: u8) -> bool {
        if self.flaw == Flaw::CreateWhileDying { return self.domains[d as usize].life != Life::Free }
        let mut at = d;
        loop {
            let x = self.domains[at as usize];
            if x.life != Life::Alive { return false }
            if at == ROOT { return true }
            at = x.parent;
        }
    }

    /// Makes a child, moving `grant` units out of `parent`'s budget.
    pub fn create(&mut self, parent: u8, grant: u8) -> Result<Cap, No> {
        if !self.can_make(parent) { return Err(No::Dead) }
        if self.domains[parent as usize].budget < grant { return Err(No::Budget) }
        let Some(slot) = (0..DOMAINS).find(|&s| self.domains[s].life == Life::Free) else { return Err(No::Exhausted) };
        if self.flaw != Flaw::FreeChild { self.domains[parent as usize].budget -= grant }
        let generation = self.domains[slot].generation.wrapping_add(1);
        self.domains[slot] = Domain { life: Life::Alive, parent, generation, budget: grant, objects: 0 };
        Ok(Cap { slot: slot as u8, generation })
    }

    /// Makes an Endpoint, a Signal, or any other kernel object.
    pub fn alloc(&mut self, d: u8) -> Result<(), No> {
        if !self.can_make(d) { return Err(No::Dead) }
        let x = &mut self.domains[d as usize];
        if x.budget == 0 { return Err(No::Budget) }
        x.budget -= 1;
        x.objects += 1;
        Ok(())
    }

    pub fn free(&mut self, d: u8) -> Result<(), No> {
        let x = &mut self.domains[d as usize];
        if x.life != Life::Alive { return Err(No::Dead) }
        if x.objects == 0 { return Err(No::Nothing) }
        x.objects -= 1;
        x.budget += 1;
        Ok(())
    }

    /// One of `d`'s objects has gone where the kernel can't take it back.
    pub fn pin(&mut self, d: u8, pin: usize) -> Result<(), No> {
        if self.pins[pin].is_some() { return Err(No::Exhausted) }
        let x = &mut self.domains[d as usize];
        if x.life != Life::Alive { return Err(No::Dead) }
        if x.objects == 0 { return Err(No::Nothing) }
        x.objects -= 1;
        self.pins[pin] = Some(d);
        Ok(())
    }

    /// The Master has stopped, and whoever is charged gets the unit back.
    pub fn unpin(&mut self, pin: usize) -> Result<(), No> {
        let Some(d) = self.pins[pin] else { return Err(No::Nothing) };
        self.domains[d as usize].budget += 1;
        if self.flaw != Flaw::UnpinKeepsCharge { self.pins[pin] = None }
        Ok(())
    }

    /// `by` is the parent, holding `cap`. A stale capability does nothing.
    pub fn kill(&mut self, cap: Cap, by: u8) -> Result<(), No> {
        let x = self.domains[cap.slot as usize];
        if x.life == Life::Free { return Err(No::Stale) }
        if x.generation != cap.generation && self.flaw != Flaw::NoGeneration { return Err(No::Stale) }
        if x.parent != by && self.flaw != Flaw::AnyoneKills { return Err(No::NotParent) }
        if cap.slot == ROOT { return Err(No::NotParent) }
        self.domains[cap.slot as usize].life = Life::Dying;
        Ok(())
    }

    /// One bounded unit of teardown. As with leases, a kernel calls this until
    /// it returns false, and drops its lock between calls.
    pub fn advance(&mut self) -> bool {
        for d in 0..DOMAINS {
            if self.domains[d].life != Life::Dying { continue }
            // Children first: they must be gone before their budget can rise.
            let mut waiting = false;
            for c in 0..DOMAINS {
                let x = self.domains[c];
                if c == d || x.life == Life::Free || x.parent != d as u8 { continue }
                if self.flaw == Flaw::KillSkipsChildren { self.domains[c].parent = self.domains[d].parent; continue }
                waiting = true;
                if x.life == Life::Alive { self.domains[c].life = Life::Dying; return true }
            }
            if waiting { continue }
            if self.domains[d].objects > 0 {
                self.domains[d].objects -= 1;
                self.domains[d].budget += 1;
                return true;
            }
            self.finish(d as u8);
            return true;
        }
        false
    }

    /// Everything of `d`'s has gone but its pins, whose charges move up.
    fn finish(&mut self, d: u8) {
        let parent = self.domains[d as usize].parent;
        for p in 0..PINS {
            if self.pins[p] != Some(d) { continue }
            match self.flaw {
                Flaw::RefundPinAtDeath => { self.domains[parent as usize].budget += 1; self.pins[p] = Some(parent) }
                Flaw::ChargeDiesWithDomain => self.pins[p] = None,
                _ => self.pins[p] = Some(parent),
            }
        }
        self.domains[parent as usize].budget += self.domains[d as usize].budget;
        let generation = self.domains[d as usize].generation;
        self.domains[d as usize] = Domain { generation, ..EMPTY };
    }
}
