//! Writing images, for host tools. The parser's rules are the only rules: what's
//! written here is parsed before it's returned, so a bad one can't leave.
use super::*;
use alloc::vec::Vec;

/// A segment with its bytes.
pub struct Part<'a> { pub va: u64, pub mem_len: u64, pub flags: u32, pub data: &'a [u8] }

fn pad(o: &mut Vec<u8>) { o.resize((o.len() as u64).next_multiple_of(PAGE) as usize, 0) }

pub fn image(entry: u64, stack: u64, parts: &[Part]) -> Result<Vec<u8>, Bad> {
    let mut o = Vec::new();
    o.extend_from_slice(&IMAGE_MAGIC);
    o.extend_from_slice(&VERSION.to_le_bytes());
    o.extend_from_slice(&0u64.to_le_bytes());
    o.extend_from_slice(&entry.to_le_bytes());
    o.extend_from_slice(&stack.to_le_bytes());
    o.extend_from_slice(&(parts.len() as u32).to_le_bytes());
    o.resize(IMAGE_HEADER, 0);
    let mut off = ((IMAGE_HEADER + parts.len() * SEGMENT_BYTES) as u64).next_multiple_of(PAGE);
    for p in parts {
        for x in [p.va, p.mem_len, off, p.data.len() as u64] { o.extend_from_slice(&x.to_le_bytes()) }
        o.extend_from_slice(&p.flags.to_le_bytes());
        o.extend_from_slice(&[0; 4]);
        off = (off + p.data.len() as u64).next_multiple_of(PAGE);
    }
    pad(&mut o);
    for p in parts {
        o.extend_from_slice(p.data);
        pad(&mut o);
    }
    let n = o.len() as u64;
    o[8..16].copy_from_slice(&n.to_le_bytes());
    Image::parse(&o)?;
    Ok(o)
}

/// `images` in any order. They're written sorted, so the order given can't
/// change the bytes.
pub fn bundle(chip: &str, images: &[(&str, &[u8])]) -> Result<Vec<u8>, Bad> {
    if chip.len() > CHIP_BYTES { return Err(Bad::Chip) }
    let mut sorted: Vec<&(&str, &[u8])> = images.iter().collect();
    sorted.sort_by_key(|x| x.0);
    let mut o = Vec::new();
    o.extend_from_slice(&BUNDLE_MAGIC);
    o.extend_from_slice(&VERSION.to_le_bytes());
    o.resize(BUNDLE_HEADER, 0);
    o[48..52].copy_from_slice(&(images.len() as u32).to_le_bytes());
    o[56..56 + chip.len()].copy_from_slice(chip.as_bytes());
    let mut off = ((BUNDLE_HEADER + images.len() * ENTRY_BYTES) as u64).next_multiple_of(PAGE);
    for (name, data) in sorted.iter().map(|x| **x) {
        if name.len() > NAME_BYTES { return Err(Bad::Name) }
        let mut field = [0u8; NAME_BYTES];
        field[..name.len()].copy_from_slice(name.as_bytes());
        o.extend_from_slice(&field);
        o.extend_from_slice(&off.to_le_bytes());
        o.extend_from_slice(&(data.len() as u64).to_le_bytes());
        off = (off + data.len() as u64).next_multiple_of(PAGE);
    }
    pad(&mut o);
    for (_, data) in sorted.iter().map(|x| **x) {
        o.extend_from_slice(data);
        pad(&mut o);
    }
    let n = o.len() as u64;
    o[40..48].copy_from_slice(&n.to_le_bytes());
    let d = sha256(&o[40..]);
    o[8..40].copy_from_slice(&d);
    Bundle::parse(&o)?;
    Ok(o)
}
