//! CDS 6.4 to 6.7: the format on the ring. Plain functions on bytes, so that a
//! hostile peer's input has one place to go wrong.

/// A ring cell, and how a message is measured.
pub type Cell = [u64; 8];
pub const CELL_BYTES: usize = 64;
pub const HEADER_BYTES: usize = 24;
/// CDS 6.6. Larger data moves in Memory.
pub const MAX_MESSAGE: u32 = 64 * 1024;

/// Every interface has a destructor, so it has one number (CDS 6.20).
pub const OP_DESTROY: u16 = 0;
/// Opcodes from here up belong to the session, not to an interface.
pub const OP_RESERVED: u16 = 0xfff0;
pub const OP_RESET: u16 = 0xfffd;
pub const OP_FAILED: u16 = 0xfffe;
pub const OP_REPLY: u16 = 0xffff;

/// CDS 6.13.
#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub enum Class { Reliable, State, Accumulate }

/// Why a session has to end: CDS 6.9's list, and nothing else.
#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub enum Violation {
    /// The ring's indices can't be true.
    Ring,
    /// A header that can't be: its size, its class or its CapRefs.
    Frame,
    /// An ID above the allocation high-water mark, or of the wrong side.
    Id,
    /// A message that can't be right whatever the interface: a reply to no
    /// call, a destructor for an object the sender doesn't own, too many calls.
    Invalid,
}

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub struct Header { pub object: u64, pub call: u64, pub size: u32, pub opcode: u16, pub class: Class, pub refs: u8 }

impl Header {
    pub fn encode(&self, out: &mut [u8]) {
        out[0..8].copy_from_slice(&self.object.to_le_bytes());
        out[8..16].copy_from_slice(&self.call.to_le_bytes());
        out[16..20].copy_from_slice(&self.size.to_le_bytes());
        out[20..22].copy_from_slice(&self.opcode.to_le_bytes());
        out[22] = match self.class { Class::Reliable => 0, Class::State => 1, Class::Accumulate => 2 };
        out[23] = self.refs;
    }
    /// Refuses what can't be valid. `max` is this session's message limit.
    pub fn decode(b: &[u8], max: u32) -> Result<Header, Violation> {
        let u64_at = |i: usize| { let mut x = [0; 8]; x.copy_from_slice(&b[i..i + 8]); u64::from_le_bytes(x) };
        let size = u32::from_le_bytes([b[16], b[17], b[18], b[19]]);
        let class = match b[22] { 0 => Class::Reliable, 1 => Class::State, 2 => Class::Accumulate, _ => return Err(Violation::Frame) };
        let refs = b[23];
        if (size as usize) < HEADER_BYTES + refs as usize * 4 || size > max { return Err(Violation::Frame) }
        Ok(Header { object: u64_at(0), call: u64_at(8), size, opcode: u16::from_le_bytes([b[20], b[21]]), class, refs })
    }
}

/// Whole cells for `bytes`.
pub fn cells(bytes: usize) -> u32 { bytes.div_ceil(CELL_BYTES) as u32 }

pub fn pack(b: &[u8]) -> Cell {
    let mut c = [0u64; 8];
    for (i, w) in c.iter_mut().enumerate() {
        let mut x = [0u8; 8];
        let at = i * 8;
        if at < b.len() { let n = (b.len() - at).min(8); x[..n].copy_from_slice(&b[at..at + n]) }
        *w = u64::from_le_bytes(x);
    }
    c
}
pub fn unpack(c: &Cell, out: &mut [u8; CELL_BYTES]) {
    for (i, w) in c.iter().enumerate() { out[i * 8..i * 8 + 8].copy_from_slice(&w.to_le_bytes()) }
}
