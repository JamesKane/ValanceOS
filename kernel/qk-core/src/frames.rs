//! Pages for the kernel to use. They come from runs of free memory and aren't
//! given back yet: nothing here ends a domain's memory, because budgets aren't in.
use crate::PAGE;

pub const MAX_RUNS: usize = 64;

#[derive(Clone, Copy)]
struct Run { next: u64, end: u64 }

pub struct Frames { runs: [Run; MAX_RUNS], n: usize, taken: u64 }

impl Frames {
    pub const fn new() -> Frames { Frames { runs: [Run { next: 0, end: 0 }; MAX_RUNS], n: 0, taken: 0 } }
    /// Page 0 never goes out: a physical address of 0 means none, in a table.
    /// More runs than fit are left unused, which wastes them and harms nothing.
    pub fn add(&mut self, base: u64, len: u64) {
        let next = base.max(PAGE).next_multiple_of(PAGE);
        let end = (base + len) & !(PAGE - 1);
        if next < end && self.n < MAX_RUNS {
            self.runs[self.n] = Run { next, end };
            self.n += 1;
        }
    }
    pub fn take(&mut self) -> Option<u64> {
        let r = self.runs[..self.n].iter_mut().find(|r| r.next < r.end)?;
        let p = r.next;
        r.next += PAGE;
        self.taken += 1;
        Some(p)
    }
    pub fn taken(&self) -> u64 { self.taken }
    pub fn left(&self) -> u64 { self.runs[..self.n].iter().map(|r| (r.end - r.next) / PAGE).sum() }
}
impl Default for Frames { fn default() -> Self { Self::new() } }
