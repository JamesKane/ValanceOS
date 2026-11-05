//! The kernel's logic, with no `unsafe` and nothing that needs a machine: memory
//! goes through `Phys`, so all of this runs on a host. `qk-arch-*` is the rest.
//!
//! So far this is what it takes to run a program in a domain of its own. The
//! object graph is still in `experiments/lease`, and isn't part of the kernel yet.
#![no_std]
#![forbid(unsafe_code)]

pub mod frames;
pub mod load;
pub mod mmu;
pub mod sched;
pub mod sys;

pub const PAGE: u64 = 4096;

/// Physical memory, as the kernel reaches it.
pub trait Phys {
    fn read(&self, table: u64, i: usize) -> u64;
    fn write(&mut self, table: u64, i: usize, v: u64);
    fn zero(&mut self, page: u64);
    fn put(&mut self, at: u64, bytes: &[u8]);
    fn get(&self, at: u64, out: &mut [u8]);
}
