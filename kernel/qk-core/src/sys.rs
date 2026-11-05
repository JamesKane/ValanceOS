//! What a domain can ask, and what can go wrong with one. Numbers carry on from
//! `qos`'s, and this is the start of them.
pub const SYS_DEBUG: u64 = 26;
pub const SYS_EXIT: u64 = 27;
pub const SYS_STOP: u64 = 28;
/// What a call that can't be done returns. Nothing is the matter with the kernel.
pub const REFUSED: u64 = u64::MAX;
/// The longest a single debug write can be.
pub const DEBUG_MAX: u64 = 256;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Call {
    Debug { at: u64, len: u64 },
    Exit(u64),
    /// Stops the machine once `leave` domains or fewer are left, and otherwise says
    /// how many are. A test aid like `debug`: nothing can end a domain from outside
    /// yet, so a run with a spinner in it has no other way to finish.
    Stop { leave: u64 },
    Unknown,
}

pub fn decode(number: u64, a: u64, b: u64) -> Call {
    match number {
        SYS_DEBUG => Call::Debug { at: a, len: b },
        SYS_EXIT => Call::Exit(a),
        SYS_STOP => Call::Stop { leave: a },
        _ => Call::Unknown,
    }
}

/// Why a domain trapped, from `ESR_EL1`.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Trap { Call, Instruction, Data, Pc, Sp, Illegal, Other(u8) }

pub fn classify(esr: u64) -> Trap {
    match (esr >> 26) & 0x3f {
        0x15 => Trap::Call,
        0x20 => Trap::Instruction,
        0x24 => Trap::Data,
        0x22 => Trap::Pc,
        0x26 => Trap::Sp,
        0x00 | 0x0e | 0x18 => Trap::Illegal,
        n => Trap::Other(n as u8),
    }
}

/// The virtual timer's line. It's PPI 11 on both QEMU's `virt` and Sky1.
pub const TIMER_LINE: u32 = 27;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Irq { Timer, Spurious, Other(u32) }

/// What `ICC_IAR1_EL1` said. 1020 to 1023 aren't lines: there was nothing to take.
pub fn interrupt(id: u32) -> Irq {
    match id {
        TIMER_LINE => Irq::Timer,
        1020..=1023 => Irq::Spurious,
        n => Irq::Other(n),
    }
}
