//! The core library: what every native program stands on, in place of libc.
//! `docs/03-core-library.md` is the argument. No dependency but `qos`, and no
//! `unsafe`: that stays in `qos`, where it is audited.
#![no_std]
#![forbid(unsafe_code)]
extern crate alloc;

pub mod session;
pub mod wait;
