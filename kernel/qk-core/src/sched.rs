//! Who runs next. Round robin, and only that: it's what stops a program keeping the
//! machine, and SchedContext (Q-7) is what replaces it.
//!
//! The one running isn't in the queue. It goes back on the end if it was stopped,
//! and doesn't if it finished.

/// A slice is this fraction of a second.
pub const SLICES_A_SECOND: u64 = 100;

/// A slice in counter ticks. A counter too slow to give one is no use, so `None`.
pub fn slice(hz: u64) -> Option<u64> { (hz >= SLICES_A_SECOND).then_some(hz / SLICES_A_SECOND) }

pub struct Queue<const N: usize> { ids: [usize; N], head: usize, len: usize }

impl<const N: usize> Queue<N> {
    pub const fn new() -> Self { Queue { ids: [0; N], head: 0, len: 0 } }
    pub fn len(&self) -> usize { self.len }
    pub fn is_empty(&self) -> bool { self.len == 0 }
    /// False if it's full, or it has this one already: running twice at once is
    /// the one thing a queue mustn't allow.
    pub fn add(&mut self, id: usize) -> bool {
        if self.len == N || (0..self.len).any(|i| self.ids[(self.head + i) % N] == id) { return false }
        self.ids[(self.head + self.len) % N] = id;
        self.len += 1;
        true
    }
    pub fn next(&mut self) -> Option<usize> {
        if self.len == 0 { return None }
        let id = self.ids[self.head];
        self.head = (self.head + 1) % N;
        self.len -= 1;
        Some(id)
    }
}
impl<const N: usize> Default for Queue<N> { fn default() -> Self { Self::new() } }
