//! The boot image: what the kernel starts domains from, with no ELF parser in it.
//!
//! A host tool does the ELF work at build time (`tools/vimage`) and writes this.
//! An **image** is one program, self-contained, so it's also what `spawn` takes and
//! what a parent keeps to restart a child (G.1). A **bundle** is a directory of
//! images for one chip. Programs that aren't in a bundle are ELF, and are loaded in
//! user space (G.6).
//!
//! Every number here comes from a file, so nothing is believed: `parse` checks
//! each, with no heap and no panic. An encoding is canonical, so a build is
//! reproducible, and there's one way to write any image.
//!
//! The digest finds corruption and truncation. **It proves nothing about who
//! built this.** That's a signature's job (G.12), and it isn't here.
//!
//! All numbers are little-endian.
//!
//! ```text
//! Image   0 magic "VIMG"  4 version  8 length  16 entry  24 stack bytes
//!        32 segments u32  36..64 zero, then the table, then pages
//! Segment 0 va  8 memory length  16 file offset  24 file length
//!        32 flags u32  36 zero
//! Bundle  0 magic "VBND"  4 version  8 digest of all from 40  40 length
//!        48 images u32  52 zero  56 chip, 16 bytes  72..80 zero, then the directory
//! Entry   0 name, 32 bytes  32 offset  40 length
//! ```
#![no_std]
#![forbid(unsafe_code)]
#[cfg(feature = "write")]
extern crate alloc;

mod sha256;
pub use sha256::sha256;
#[cfg(feature = "write")]
pub mod write;

pub const PAGE: u64 = 4096;
pub const VERSION: u32 = 1;
pub const IMAGE_MAGIC: [u8; 4] = *b"VIMG";
pub const BUNDLE_MAGIC: [u8; 4] = *b"VBND";
pub const IMAGE_HEADER: usize = 64;
pub const SEGMENT_BYTES: usize = 40;
pub const BUNDLE_HEADER: usize = 80;
pub const ENTRY_BYTES: usize = 48;
pub const NAME_BYTES: usize = 32;
pub const CHIP_BYTES: usize = 16;
pub const MAX_SEGMENTS: usize = 16;
pub const MAX_IMAGES: usize = 64;
pub const MAX_STACK: u64 = 1 << 30;
/// A program lives below this. `machc` places windows from here up, so a program
/// can't be linked over a device.
pub const USER_TOP: u64 = 0x4_0000_0000;

pub const READ: u32 = 1;
pub const WRITE: u32 = 2;
pub const EXEC: u32 = 4;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Bad {
    Short,
    Magic,
    Version,
    /// The length it states isn't the length it has.
    Length,
    /// A field that must be zero, so that a later version can use it.
    Reserved,
    TooMany,
    /// Not on a page boundary.
    Unaligned,
    /// Outside the file, or the sum doesn't fit.
    OutOfRange,
    /// Above `USER_TOP`, or at page 0.
    NotUser,
    Empty,
    /// More in the file than the segment holds.
    TooLong,
    /// Writable and executable, or neither readable nor executable.
    Flags,
    /// Out of order, or two on the same memory.
    Overlap,
    /// The entry isn't in executable bytes that came from the file.
    Entry,
    Stack,
    Name,
    Chip,
    Digest,
}

fn u32_at(b: &[u8], at: usize) -> u32 { u32::from_le_bytes([b[at], b[at + 1], b[at + 2], b[at + 3]]) }
fn u64_at(b: &[u8], at: usize) -> u64 {
    let mut x = [0u8; 8];
    x.copy_from_slice(&b[at..at + 8]);
    u64::from_le_bytes(x)
}
fn zero(b: &[u8]) -> bool { b.iter().all(|x| *x == 0) }
fn paged(x: u64) -> bool { x % PAGE == 0 }

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct Segment { pub va: u64, pub mem_len: u64, pub file_off: u64, pub file_len: u64, pub flags: u32 }

/// A checked image.
#[derive(Clone, Copy, Debug)]
pub struct Image<'a> { bytes: &'a [u8], count: usize, pub entry: u64, pub stack: u64 }

impl<'a> Image<'a> {
    pub fn parse(bytes: &'a [u8]) -> Result<Image<'a>, Bad> {
        if bytes.len() < IMAGE_HEADER { return Err(Bad::Short) }
        if bytes[..4] != IMAGE_MAGIC { return Err(Bad::Magic) }
        if u32_at(bytes, 4) != VERSION { return Err(Bad::Version) }
        if u64_at(bytes, 8) != bytes.len() as u64 { return Err(Bad::Length) }
        if !zero(&bytes[36..IMAGE_HEADER]) { return Err(Bad::Reserved) }
        let count = u32_at(bytes, 32) as usize;
        if count > MAX_SEGMENTS { return Err(Bad::TooMany) }
        if count == 0 { return Err(Bad::Empty) }
        let table_end = IMAGE_HEADER + count * SEGMENT_BYTES;
        if bytes.len() < table_end { return Err(Bad::Short) }
        let (entry, stack) = (u64_at(bytes, 16), u64_at(bytes, 24));
        if stack == 0 || !paged(stack) || stack > MAX_STACK { return Err(Bad::Stack) }

        let image = Image { bytes, count, entry, stack };
        let mut last_end = PAGE;
        let mut next_file = (table_end as u64).next_multiple_of(PAGE);
        let mut entered = false;
        for (i, s) in image.segments().enumerate() {
            let raw = IMAGE_HEADER + SEGMENT_BYTES * i;
            if !zero(&bytes[raw + 36..raw + 40]) { return Err(Bad::Reserved) }
            if s.mem_len == 0 { return Err(Bad::Empty) }
            if !paged(s.va) || !paged(s.file_off) { return Err(Bad::Unaligned) }
            let end = s.va.checked_add(s.mem_len).ok_or(Bad::OutOfRange)?;
            if s.va < PAGE || end > USER_TOP { return Err(Bad::NotUser) }
            if s.file_len > s.mem_len { return Err(Bad::TooLong) }
            let file_end = s.file_off.checked_add(s.file_len).ok_or(Bad::OutOfRange)?;
            if file_end > bytes.len() as u64 { return Err(Bad::OutOfRange) }
            if s.flags & !(READ | WRITE | EXEC) != 0 || s.flags & (READ | EXEC) == 0 || s.flags & (WRITE | EXEC) == WRITE | EXEC { return Err(Bad::Flags) }
            // In order, by memory and by file, each with pages of its own.
            if s.va < last_end || s.file_off < next_file { return Err(Bad::Overlap) }
            last_end = end.next_multiple_of(PAGE);
            next_file = file_end.next_multiple_of(PAGE);
            if s.flags & EXEC != 0 && entry >= s.va && entry - s.va < s.file_len { entered = true }
        }
        if !entered { return Err(Bad::Entry) }
        // Nothing after the last page written: one image, one encoding.
        if next_file != bytes.len() as u64 { return Err(Bad::Length) }
        Ok(image)
    }
    pub fn segments(&self) -> impl Iterator<Item = Segment> + 'a {
        let b = self.bytes;
        (0..self.count).map(move |i| {
            let at = IMAGE_HEADER + i * SEGMENT_BYTES;
            Segment { va: u64_at(b, at), mem_len: u64_at(b, at + 8), file_off: u64_at(b, at + 16), file_len: u64_at(b, at + 24), flags: u32_at(b, at + 32) }
        })
    }
    /// What goes at the start of a segment. The rest of it is zero. `s` has to be
    /// one of this image's, and for any other this is empty.
    pub fn payload(&self, s: &Segment) -> &'a [u8] {
        let (a, b) = (s.file_off as usize, s.file_off.saturating_add(s.file_len) as usize);
        self.bytes.get(a..b).unwrap_or(&[])
    }
    pub fn bytes(&self) -> &'a [u8] { self.bytes }
}

/// A checked bundle. Its images are checked too, and the digest has matched.
#[derive(Clone, Copy, Debug)]
pub struct Bundle<'a> { bytes: &'a [u8], count: usize }

impl<'a> Bundle<'a> {
    pub fn parse(bytes: &'a [u8]) -> Result<Bundle<'a>, Bad> {
        if bytes.len() < BUNDLE_HEADER { return Err(Bad::Short) }
        if bytes[..4] != BUNDLE_MAGIC { return Err(Bad::Magic) }
        if u32_at(bytes, 4) != VERSION { return Err(Bad::Version) }
        if u64_at(bytes, 40) != bytes.len() as u64 { return Err(Bad::Length) }
        if sha256(&bytes[40..]) != bytes[8..40] { return Err(Bad::Digest) }
        if !zero(&bytes[52..56]) || !zero(&bytes[72..BUNDLE_HEADER]) { return Err(Bad::Reserved) }
        let count = u32_at(bytes, 48) as usize;
        if count > MAX_IMAGES { return Err(Bad::TooMany) }
        if count == 0 { return Err(Bad::Empty) }
        let dir_end = BUNDLE_HEADER + count * ENTRY_BYTES;
        if bytes.len() < dir_end { return Err(Bad::Short) }
        text(&bytes[56..72])?;
        let bundle = Bundle { bytes, count };
        let mut next = (dir_end as u64).next_multiple_of(PAGE);
        let mut last_name: &[u8] = &[];
        for i in 0..count {
            let at = BUNDLE_HEADER + i * ENTRY_BYTES;
            let raw = &bytes[at..at + NAME_BYTES];
            text(raw)?;
            // Sorted by name, and files in that order, so no two are the same.
            if raw <= last_name { return Err(Bad::Name) }
            last_name = raw;
            let (off, len) = (u64_at(bytes, at + 32), u64_at(bytes, at + 40));
            if !paged(off) { return Err(Bad::Unaligned) }
            if off != next { return Err(Bad::Overlap) }
            let end = off.checked_add(len).ok_or(Bad::OutOfRange)?;
            if end > bytes.len() as u64 { return Err(Bad::OutOfRange) }
            Image::parse(&bytes[off as usize..end as usize])?;
            next = end.next_multiple_of(PAGE);
        }
        if next != bytes.len() as u64 { return Err(Bad::Length) }
        Ok(bundle)
    }
    pub fn chip(&self) -> &'a str { name_of(&self.bytes[56..72]) }
    pub fn len(&self) -> usize { self.count }
    pub fn is_empty(&self) -> bool { self.count == 0 }
    pub fn names(&self) -> impl Iterator<Item = &'a str> + 'a {
        let (b, n) = (self.bytes, self.count);
        (0..n).map(move |i| { let at = BUNDLE_HEADER + i * ENTRY_BYTES; name_of(&b[at..at + NAME_BYTES]) })
    }
    pub fn find(&self, name: &str) -> Option<Image<'a>> {
        (0..self.count).find_map(|i| {
            let at = BUNDLE_HEADER + i * ENTRY_BYTES;
            if name_of(&self.bytes[at..at + NAME_BYTES]) != name { return None }
            let (off, len) = (u64_at(self.bytes, at + 32) as usize, u64_at(self.bytes, at + 40) as usize);
            Image::parse(&self.bytes[off..off + len]).ok()
        })
    }
    /// Refuses a bundle built for another chip: its programs are linked against
    /// that chip's fixed addresses.
    pub fn for_chip(&self, chip: &str) -> Result<(), Bad> { if self.chip() == chip { Ok(()) } else { Err(Bad::Chip) } }
}

/// A name in a fixed field: printable ASCII, not empty, then zeros to the end.
fn text(b: &[u8]) -> Result<(), Bad> {
    let n = b.iter().position(|x| *x == 0).unwrap_or(b.len());
    if n == 0 || !zero(&b[n..]) || !b[..n].iter().all(|x| x.is_ascii_graphic()) { return Err(Bad::Name) }
    Ok(())
}
fn name_of(b: &[u8]) -> &str {
    let n = b.iter().position(|x| *x == 0).unwrap_or(b.len());
    core::str::from_utf8(&b[..n]).unwrap_or("")
}
