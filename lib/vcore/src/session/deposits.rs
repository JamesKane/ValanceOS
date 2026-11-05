//! CDS 6.24 to 6.26. Capabilities don't travel in rings: they wait here, in the
//! service, under a session-local number that does. Everything held counts
//! against the session's quota and expires, and a CapRef is never reused.
use alloc::vec::Vec;

#[derive(Clone, Debug)]
struct Held<T> { reference: u32, expires: u64, cap: T }

#[derive(Clone, Debug)]
pub struct Deposits<T> { next: u32, held: Vec<Held<T>>, limit: usize, life: u64 }

impl<T> Deposits<T> {
    /// `life` is how long, in nanoseconds, an uncollected one lasts.
    pub fn new(limit: usize, life: u64) -> Option<Self> {
        let mut held = Vec::new();
        held.try_reserve_exact(limit).ok()?;
        Some(Deposits { next: 1, held, limit, life })
    }
    /// `Err` hands it back: this session has spent its quota.
    pub fn put(&mut self, cap: T, now: u64) -> Result<u32, T> {
        if self.held.len() >= self.limit { return Err(cap) }
        let reference = self.next;
        self.next = self.next.wrapping_add(1).max(1);
        self.held.push(Held { reference, expires: now.saturating_add(self.life), cap });
        Ok(reference)
    }
    /// An unknown CapRef is a Tier 1 failure, so this is `None`, not an end.
    pub fn take(&mut self, reference: u32) -> Option<T> {
        let i = self.held.iter().position(|h| h.reference == reference)?;
        Some(self.held.swap_remove(i).cap)
    }
    /// Closes what nobody collected. Returns how many.
    pub fn expire(&mut self, now: u64) -> usize {
        let before = self.held.len();
        self.held.retain(|h| h.expires > now);
        before - self.held.len()
    }
    pub fn len(&self) -> usize { self.held.len() }
    pub fn is_empty(&self) -> bool { self.held.is_empty() }
}
