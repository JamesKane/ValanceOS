//! A program into a domain's address space.
use crate::{PAGE, Phys, frames::Frames, mmu::{self, Access, No}};
use bootimage::{EXEC, Image, WRITE};

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct Start { pub pc: u64, pub sp: u64 }

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Bad {
    Map(No),
    /// In a 2 MiB span whose tables are shared with the kernel, or above them.
    OverKernel,
}
impl From<No> for Bad { fn from(n: No) -> Bad { Bad::Map(n) } }

/// `floor` is the lowest address the kernel maps, on a 2 MiB boundary. The stack
/// goes at the top of what's below it, with an unmapped page beneath it, so that
/// running off the end of it is a fault and not someone else's memory.
pub fn load(image: &Image, root: u64, floor: u64, phys: &mut impl Phys, frames: &mut Frames) -> Result<Start, Bad> {
    let sp = floor;
    let stack_base = sp - image.stack;
    for s in image.segments() {
        let end = (s.va + s.mem_len).next_multiple_of(PAGE);
        // The guard page is part of what a program can't have.
        if end > stack_base - PAGE { return Err(Bad::OverKernel) }
        let access = if s.flags & EXEC != 0 { Access::UserRx } else if s.flags & WRITE != 0 { Access::UserRw } else { Access::UserRo };
        let data = image.payload(&s);
        let mut va = s.va;
        while va < end {
            let page = frames.take().ok_or(No::Memory)?;
            phys.zero(page);
            let at = (va - s.va) as usize;
            if at < data.len() { phys.put(page, &data[at..data.len().min(at + PAGE as usize)]) }
            mmu::map(root, va, page, access, phys, frames)?;
            va += PAGE;
        }
    }
    let mut va = stack_base;
    while va < sp {
        let page = frames.take().ok_or(No::Memory)?;
        phys.zero(page);
        mmu::map(root, va, page, Access::UserRw, phys, frames)?;
        va += PAGE;
    }
    Ok(Start { pc: image.entry, sp })
}
