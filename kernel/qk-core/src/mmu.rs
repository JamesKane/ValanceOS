//! aarch64's stage 1 tables, 4 KiB pages, 48 bits, as data. Nothing here touches a
//! register. An `Access` names what a page is for, so a page that's both writable
//! and executable can't be asked for.
use crate::{PAGE, Phys, frames::Frames};

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Access { KernelRx, KernelRo, KernelRw, Device, UserRx, UserRo, UserRw }

const VALID: u64 = 1;
const TABLE: u64 = 1 << 1;
const PAGE_BIT: u64 = 1 << 1;
const ATTR_DEVICE: u64 = 1 << 2;
const AP_EL0: u64 = 1 << 6;
const AP_RO: u64 = 1 << 7;
const INNER: u64 = 3 << 8;
const AF: u64 = 1 << 10;
const PXN: u64 = 1 << 53;
const UXN: u64 = 1 << 54;
const ADDR: u64 = 0x0000_ffff_ffff_f000;

/// A last-level entry. EL0 may never run what EL1 can write, and EL1 never runs
/// what EL0 can reach.
pub fn entry(pa: u64, a: Access) -> u64 {
    let flags = match a {
        Access::KernelRx => AP_RO | UXN,
        Access::KernelRo => AP_RO | UXN | PXN,
        Access::KernelRw => UXN | PXN,
        Access::Device => ATTR_DEVICE | UXN | PXN,
        Access::UserRx => AP_EL0 | AP_RO | PXN,
        Access::UserRo => AP_EL0 | AP_RO | UXN | PXN,
        Access::UserRw => AP_EL0 | UXN | PXN,
    };
    pa | flags | VALID | PAGE_BIT | AF | if a == Access::Device { 0 } else { INNER }
}

fn index(va: u64, level: u32) -> usize { ((va >> (39 - 9 * level)) & 511) as usize }

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum No { Memory, Taken, Unaligned, OutOfRange }

/// Makes an empty top-level table.
pub fn new_root(phys: &mut impl Phys, frames: &mut Frames) -> Result<u64, No> {
    let t = frames.take().ok_or(No::Memory)?;
    phys.zero(t);
    Ok(t)
}

/// Maps one page. A page already mapped is refused: nothing here replaces a
/// mapping, so a program can't be laid over something else.
pub fn map(root: u64, va: u64, pa: u64, a: Access, phys: &mut impl Phys, frames: &mut Frames) -> Result<(), No> {
    if va % PAGE != 0 || pa % PAGE != 0 { return Err(No::Unaligned) }
    if va >> 48 != 0 || pa & !ADDR != 0 { return Err(No::OutOfRange) }
    let mut table = root;
    for level in 0..3 {
        let i = index(va, level);
        let e = phys.read(table, i);
        table = if e & VALID != 0 { e & ADDR } else {
            let t = frames.take().ok_or(No::Memory)?;
            phys.zero(t);
            phys.write(table, i, t | VALID | TABLE);
            t
        };
    }
    let i = index(va, 3);
    if phys.read(table, i) & VALID != 0 { return Err(No::Taken) }
    phys.write(table, i, entry(pa, a));
    Ok(())
}

/// A new top level sharing the last-level tables of `src`. Anything mapped in it
/// later gets tables of its own, as long as it isn't in a 2 MiB span `src` uses,
/// and `load` holds a program to that.
pub fn clone_root(src: u64, phys: &mut impl Phys, frames: &mut Frames) -> Result<u64, No> {
    fn copy(from: u64, level: u32, phys: &mut impl Phys, frames: &mut Frames) -> Result<u64, No> {
        let to = frames.take().ok_or(No::Memory)?;
        phys.zero(to);
        for i in 0..512 {
            let e = phys.read(from, i);
            if e & VALID == 0 { continue }
            let v = if level < 2 { copy(e & ADDR, level + 1, phys, frames)? | (e & !ADDR) } else { e };
            phys.write(to, i, v);
        }
        Ok(to)
    }
    copy(src, 0, phys, frames)
}

/// The last-level entry for `va`, walking as the hardware would.
pub fn walk(root: u64, va: u64, phys: &impl Phys) -> Option<u64> {
    if va >> 48 != 0 { return None }
    let mut table = root;
    for level in 0..3 {
        let e = phys.read(table, index(va, level));
        if e & VALID == 0 { return None }
        table = e & ADDR;
    }
    let e = phys.read(table, index(va, 3));
    (e & VALID != 0).then_some(e)
}

/// Where EL0 could read `va`, and nowhere else: the kernel's own pages are mapped
/// in every domain's tables, so being mapped proves nothing.
pub fn user_readable(root: u64, va: u64, phys: &impl Phys) -> Option<u64> {
    let e = walk(root, va, phys)?;
    (e & AP_EL0 != 0).then_some((e & ADDR) | (va & (PAGE - 1)))
}

/// Copies what a program named into `out`. A syscall never dereferences a
/// program's pointer: every page is checked as EL0 would be, whatever it asks for.
pub fn copy_from_user(root: u64, va: u64, out: &mut [u8], phys: &impl Phys) -> bool {
    let mut done = 0;
    while done < out.len() {
        let Some(at) = va.checked_add(done as u64) else { return false };
        let Some(pa) = user_readable(root, at, phys) else { return false };
        let n = ((PAGE - at % PAGE) as usize).min(out.len() - done);
        phys.get(pa, &mut out[done..done + n]);
        done += n;
    }
    true
}
