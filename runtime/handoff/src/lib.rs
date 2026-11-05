//! What the loader hands the kernel: where everything is, what memory is whose,
//! and a seed drawn fresh for this boot. `docs/kernel/08-handoff.md` is the
//! argument, and states the machine's condition at entry.
//!
//! `parse` is the kernel's, and believes nothing. `Regions` and `write` are the
//! loader's, and need no heap, so all the fiddly part of turning a firmware's
//! memory map into this can be tested on a host.
//!
//! ```text
//!  0 magic "VHND"  4 version  8 length  16 seed, 32 bytes
//! 48 entropy u32  52 EL u32  56 handoff  64 RSDP  72 DTB  80 bundle  88 bundle length
//! 96 stack top  104 regions u32  108..128 zero, then the regions
//! Region  0 base  8 length  16 kind u32  20 zero
//! ```
//! All little-endian. An address is physical, and 0 means there's none.
#![no_std]
#![forbid(unsafe_code)]

pub const MAGIC: [u8; 4] = *b"VHND";
pub const VERSION: u32 = 1;
pub const HEADER: usize = 128;
pub const REGION_BYTES: usize = 24;
pub const MAX_REGIONS: usize = 512;
pub const PAGE: u64 = 4096;

/// Where the seed's entropy came from.
pub const FROM_FIRMWARE: u32 = 1;
pub const FROM_CPU: u32 = 2;
/// A counter, and so hardly any: it's what's left when there's nothing else.
pub const FROM_COUNTER: u32 = 4;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
#[repr(u32)]
pub enum Kind {
    /// The kernel's to use.
    Free = 1,
    /// The loaded kernel.
    Kernel = 2,
    Bundle = 3,
    Handoff = 4,
    Stack = 5,
    /// ACPI tables or a devicetree: to be read, then the kernel's to reclaim.
    Tables = 6,
    /// Firmware's, for as long as the machine runs: never touched.
    Reserved = 7,
    /// UEFI runtime services.
    Runtime = 8,
    /// Reported bad.
    Unusable = 9,
}
impl Kind {
    fn of(v: u32) -> Option<Kind> {
        use Kind::*;
        [Free, Kernel, Bundle, Handoff, Stack, Tables, Reserved, Runtime, Unusable].into_iter().find(|k| *k as u32 == v)
    }
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct Region { pub base: u64, pub len: u64, pub kind: Kind }
impl Region {
    pub fn end(&self) -> u64 { self.base + self.len }
    fn holds(&self, a: u64) -> bool { a >= self.base && a < self.end() }
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Bad {
    Short,
    Magic,
    Version,
    Length,
    Reserved,
    TooMany,
    Unaligned,
    Empty,
    /// The sum doesn't fit.
    OutOfRange,
    UnknownKind,
    /// Out of order, or on the same memory.
    Overlap,
    /// Two neighbours of a kind: there's one way to write a map.
    NotMerged,
    /// EL1 and EL2 are all a kernel can be started at.
    Level,
    /// All zeros, or no source named, or one that doesn't exist.
    Seed,
    /// An address that isn't in a region of the kind it has to be.
    Misplaced,
    /// More or fewer of a kind than there can be.
    Count,
}

fn u32_at(b: &[u8], at: usize) -> u32 { u32::from_le_bytes([b[at], b[at + 1], b[at + 2], b[at + 3]]) }
fn u64_at(b: &[u8], at: usize) -> u64 {
    let mut x = [0u8; 8];
    x.copy_from_slice(&b[at..at + 8]);
    u64::from_le_bytes(x)
}
fn paged(x: u64) -> bool { x % PAGE == 0 }

/// The length a handoff says it is, from its first 16 bytes, so that the kernel
/// knows how much to look at. `parse` then holds it to that.
pub fn length_of(start: &[u8]) -> Result<usize, Bad> {
    if start.len() < 16 { return Err(Bad::Short) }
    if start[..4] != MAGIC { return Err(Bad::Magic) }
    let n = u64_at(start, 8);
    if n > (HEADER + MAX_REGIONS * REGION_BYTES) as u64 { return Err(Bad::Length) }
    Ok(n as usize)
}

/// A checked handoff.
#[derive(Clone, Copy, Debug)]
pub struct Handoff<'a> {
    bytes: &'a [u8],
    count: usize,
    pub seed: [u8; 32],
    pub entropy: u32,
    pub level: u32,
    pub rsdp: u64,
    pub dtb: u64,
    pub bundle: u64,
    pub bundle_len: u64,
    pub stack_top: u64,
}

impl<'a> Handoff<'a> {
    pub fn parse(bytes: &'a [u8]) -> Result<Handoff<'a>, Bad> {
        if bytes.len() < HEADER { return Err(Bad::Short) }
        if bytes[..4] != MAGIC { return Err(Bad::Magic) }
        if u32_at(bytes, 4) != VERSION { return Err(Bad::Version) }
        if u64_at(bytes, 8) != bytes.len() as u64 { return Err(Bad::Length) }
        if bytes[108..HEADER].iter().any(|x| *x != 0) { return Err(Bad::Reserved) }
        let count = u32_at(bytes, 104) as usize;
        if count > MAX_REGIONS { return Err(Bad::TooMany) }
        if bytes.len() != HEADER + count * REGION_BYTES { return Err(Bad::Length) }
        let mut seed = [0u8; 32];
        seed.copy_from_slice(&bytes[16..48]);
        let h = Handoff { bytes, count, seed, entropy: u32_at(bytes, 48), level: u32_at(bytes, 52), rsdp: u64_at(bytes, 64), dtb: u64_at(bytes, 72),
                          bundle: u64_at(bytes, 80), bundle_len: u64_at(bytes, 88), stack_top: u64_at(bytes, 96) };
        if h.level != 1 && h.level != 2 { return Err(Bad::Level) }
        if h.entropy == 0 || h.entropy & !(FROM_FIRMWARE | FROM_CPU | FROM_COUNTER) != 0 || seed == [0; 32] { return Err(Bad::Seed) }

        let mut last: Option<Region> = None;
        let (mut bundles, mut handoffs, mut stacks, mut kernels) = (0, 0, 0, 0);
        for i in 0..count {
            let at = HEADER + i * REGION_BYTES;
            if u32_at(bytes, at + 20) != 0 { return Err(Bad::Reserved) }
            let (base, len) = (u64_at(bytes, at), u64_at(bytes, at + 8));
            let kind = Kind::of(u32_at(bytes, at + 16)).ok_or(Bad::UnknownKind)?;
            if len == 0 { return Err(Bad::Empty) }
            if !paged(base) || !paged(len) { return Err(Bad::Unaligned) }
            base.checked_add(len).ok_or(Bad::OutOfRange)?;
            let r = Region { base, len, kind };
            if let Some(l) = last {
                if r.base < l.end() { return Err(Bad::Overlap) }
                if r.base == l.end() && r.kind == l.kind { return Err(Bad::NotMerged) }
            }
            match kind {
                Kind::Bundle => bundles += 1,
                Kind::Handoff => handoffs += 1,
                Kind::Stack => stacks += 1,
                Kind::Kernel => kernels += 1,
                _ => {}
            }
            last = Some(r);
        }
        if bundles != 1 || handoffs != 1 || stacks != 1 || kernels == 0 { return Err(Bad::Count) }

        let at = |a: u64| h.regions().find(|r| r.holds(a));
        let is = |a: u64, k: &[Kind]| at(a).is_some_and(|r| k.contains(&r.kind));
        let me = u64_at(bytes, 56);
        if !is(me, &[Kind::Handoff]) { return Err(Bad::Misplaced) }
        if me.checked_add(bytes.len() as u64).is_none_or(|e| e > at(me).map_or(0, |r| r.end())) { return Err(Bad::Misplaced) }
        let end = h.bundle.checked_add(h.bundle_len).ok_or(Bad::OutOfRange)?;
        if h.bundle_len == 0 || !is(h.bundle, &[Kind::Bundle]) || end > at(h.bundle).map_or(0, |r| r.end()) { return Err(Bad::Misplaced) }
        if h.stack_top == 0 || !is(h.stack_top - 1, &[Kind::Stack]) || at(h.stack_top - 1).map(|r| r.end()) != Some(h.stack_top) { return Err(Bad::Misplaced) }
        if h.stack_top % 16 != 0 { return Err(Bad::Unaligned) }
        let tables = [Kind::Tables, Kind::Reserved, Kind::Runtime];
        if (h.rsdp != 0 && !is(h.rsdp, &tables)) || (h.dtb != 0 && !is(h.dtb, &tables)) { return Err(Bad::Misplaced) }
        Ok(h)
    }

    pub fn regions(&self) -> impl Iterator<Item = Region> + 'a {
        let (b, n) = (self.bytes, self.count);
        (0..n).filter_map(move |i| {
            let at = HEADER + i * REGION_BYTES;
            Some(Region { base: u64_at(b, at), len: u64_at(b, at + 8), kind: Kind::of(u32_at(b, at + 16))? })
        })
    }
    /// Entropy from something better than a counter. A kernel that needs secrets
    /// has to ask this: a weak seed is still a seed, and it's the kernel's to refuse.
    pub fn strong(&self) -> bool { self.entropy & (FROM_FIRMWARE | FROM_CPU) != 0 }
    pub fn free_bytes(&self) -> u64 { self.regions().filter(|r| r.kind == Kind::Free).map(|r| r.len).sum() }
}

/// A memory map being built: sorted, with no overlaps, neighbours of a kind merged.
pub struct Regions { list: [Region; MAX_REGIONS], n: usize }
impl Default for Regions { fn default() -> Self { Self::new() } }
impl Regions {
    pub const fn new() -> Regions { Regions { list: [Region { base: 0, len: 0, kind: Kind::Free }; MAX_REGIONS], n: 0 } }
    pub fn as_slice(&self) -> &[Region] { &self.list[..self.n] }

    fn insert(&mut self, at: usize, r: Region) -> Result<(), Bad> {
        if self.n == MAX_REGIONS { return Err(Bad::TooMany) }
        self.list.copy_within(at..self.n, at + 1);
        self.list[at] = r;
        self.n += 1;
        Ok(())
    }
    fn remove(&mut self, at: usize) {
        self.list.copy_within(at + 1..self.n, at);
        self.n -= 1;
    }
    fn merge_at(&mut self, at: usize) {
        if at + 1 < self.n && self.list[at].end() == self.list[at + 1].base && self.list[at].kind == self.list[at + 1].kind {
            self.list[at].len += self.list[at + 1].len;
            self.remove(at + 1);
        }
    }

    /// Lays `kind` over this range, whatever was there. So the firmware's map goes
    /// in first, and then what's been claimed from it, and the later wins.
    pub fn claim(&mut self, base: u64, len: u64, kind: Kind) -> Result<(), Bad> {
        if len == 0 { return Err(Bad::Empty) }
        if !paged(base) || !paged(len) { return Err(Bad::Unaligned) }
        let end = base.checked_add(len).ok_or(Bad::OutOfRange)?;
        let mut i = 0;
        while i < self.n {
            let r = self.list[i];
            if r.end() <= base { i += 1; continue }
            if r.base >= end { break }
            // Cut what overlaps out of this one, keeping what sticks out each side.
            self.remove(i);
            if r.base < base {
                self.insert(i, Region { base: r.base, len: base - r.base, kind: r.kind })?;
                i += 1;
            }
            if r.end() > end {
                self.insert(i, Region { base: end, len: r.end() - end, kind: r.kind })?;
                i += 1;
            }
        }
        let at = self.list[..self.n].partition_point(|r| r.base < base);
        self.insert(at, Region { base, len, kind })?;
        self.merge_at(at);
        if at > 0 { self.merge_at(at - 1) }
        Ok(())
    }
}

/// What the loader knows, apart from the map.
#[derive(Clone, Copy, Debug)]
pub struct Facts { pub seed: [u8; 32], pub entropy: u32, pub level: u32, pub at: u64, pub rsdp: u64, pub dtb: u64, pub bundle: u64, pub bundle_len: u64, pub stack_top: u64 }

/// Writes a handoff, and refuses to return one `parse` wouldn't take.
pub fn write<'a>(out: &'a mut [u8], f: &Facts, map: &Regions) -> Result<&'a [u8], Bad> {
    let n = HEADER + map.n * REGION_BYTES;
    if out.len() < n { return Err(Bad::Short) }
    let out = &mut out[..n];
    out.fill(0);
    out[..4].copy_from_slice(&MAGIC);
    out[4..8].copy_from_slice(&VERSION.to_le_bytes());
    out[8..16].copy_from_slice(&(n as u64).to_le_bytes());
    out[16..48].copy_from_slice(&f.seed);
    out[48..52].copy_from_slice(&f.entropy.to_le_bytes());
    out[52..56].copy_from_slice(&f.level.to_le_bytes());
    for (i, v) in [f.at, f.rsdp, f.dtb, f.bundle, f.bundle_len, f.stack_top].into_iter().enumerate() {
        out[56 + i * 8..64 + i * 8].copy_from_slice(&v.to_le_bytes());
    }
    out[104..108].copy_from_slice(&(map.n as u32).to_le_bytes());
    for (i, r) in map.as_slice().iter().enumerate() {
        let at = HEADER + i * REGION_BYTES;
        out[at..at + 8].copy_from_slice(&r.base.to_le_bytes());
        out[at + 8..at + 16].copy_from_slice(&r.len.to_le_bytes());
        out[at + 16..at + 20].copy_from_slice(&(r.kind as u32).to_le_bytes());
    }
    Handoff::parse(out)?;
    Ok(out)
}
