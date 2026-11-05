//! Sessions: the one protocol every service speaks (CDS §6, A.7 to A.11).
//!
//! `core` is the protocol, pure. `deposits` is how capabilities cross. `link`
//! binds both to a `qos::Link`, a WaitSet and capability calls.
pub mod core;
pub mod deposits;
pub mod link;
pub mod wire;

pub use self::core::*;
pub use self::wire::{Class, Violation};
