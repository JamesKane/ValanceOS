//! The trusted runtime: what every driver and server links. This file and
//! the generated machine crate are the only `unsafe` a domain has.
//!
//! Built for aarch64 it issues real instructions. Built with `--cfg sim` the
//! bottom layer (`hw`) is a fake kernel, so the structure can be run on the host.
#![no_std]
#[cfg(sim)]
extern crate std;
use core::marker::PhantomData;
use core::sync::atomic::{AtomicU32, Ordering, fence};

// The bottom layer. Nothing above it knows which one it got.
#[cfg(all(not(sim), target_arch = "aarch64"))]
mod hw {
    use core::arch::asm;
    // asm, not read_volatile: the instruction is then exactly this one, with
    // no writeback form the compiler might pick for a pointer walk.
    // The offset is an immediate, as a C compiler would fold it. An `ldr`
    // reaches 16 KiB; past that the sum is formed first.
    #[inline(always)]
    pub unsafe fn read32<const OFF: usize>(base: usize) -> u32 {
        let v: u32;
        if OFF < 0x4000 {
            unsafe { asm!("ldr {v:w}, [{b}, #{o}]", v = out(reg) v, b = in(reg) base, o = const OFF, options(nostack, preserves_flags)) };
        } else {
            unsafe { asm!("ldr {v:w}, [{b}]", v = out(reg) v, b = in(reg) base + OFF, options(nostack, preserves_flags)) };
        }
        v
    }
    #[inline(always)]
    pub unsafe fn write32<const OFF: usize>(base: usize, v: u32) {
        if OFF < 0x4000 {
            unsafe { asm!("str {v:w}, [{b}, #{o}]", v = in(reg) v, b = in(reg) base, o = const OFF, options(nostack, preserves_flags)) };
        } else {
            unsafe { asm!("str {v:w}, [{b}]", v = in(reg) v, b = in(reg) base + OFF, options(nostack, preserves_flags)) };
        }
    }
    // One instruction, so one single-copy access, and later loads wait for it.
    #[inline(always)]
    pub unsafe fn load64_acquire(a: usize) -> u64 {
        let v: u64;
        unsafe { asm!("ldar {v}, [{a}]", v = out(reg) v, a = in(reg) a, options(nostack, preserves_flags)) };
        v
    }
    #[inline(always)]
    pub fn publish() { unsafe { asm!("dsb st", options(nostack, preserves_flags)) } }
    /// The counter a domain reads with no system call.
    #[inline(always)]
    pub fn ticks() -> u64 { let t: u64; unsafe { asm!("mrs {}, cntvct_el0", out(reg) t, options(nomem, nostack, preserves_flags)) }; t }
    #[inline(always)]
    pub fn syscall(op: u64, a: u64, b: u64) -> u64 {
        let r: u64;
        unsafe { asm!("svc #0", inlateout("x0") a => r, in("x1") b, in("x8") op, options(nostack)) };
        r
    }
}
// The same layer for a RISC-V hart. The immediate reaches 2 KiB.
#[cfg(all(not(sim), target_arch = "riscv64"))]
mod hw {
    use core::arch::asm;
    #[inline(always)]
    pub unsafe fn read32<const OFF: usize>(base: usize) -> u32 {
        let v: u32;
        if OFF < 0x800 {
            unsafe { asm!("lw {v}, {o}({b})", v = out(reg) v, b = in(reg) base, o = const OFF, options(nostack, preserves_flags)) };
        } else {
            unsafe { asm!("lw {v}, 0({b})", v = out(reg) v, b = in(reg) base + OFF, options(nostack, preserves_flags)) };
        }
        v
    }
    #[inline(always)]
    pub unsafe fn write32<const OFF: usize>(base: usize, v: u32) {
        if OFF < 0x800 {
            unsafe { asm!("sw {v}, {o}({b})", v = in(reg) v, b = in(reg) base, o = const OFF, options(nostack, preserves_flags)) };
        } else {
            unsafe { asm!("sw {v}, 0({b})", v = in(reg) v, b = in(reg) base + OFF, options(nostack, preserves_flags)) };
        }
    }
    #[inline(always)]
    pub unsafe fn load64_acquire(a: usize) -> u64 {
        let v: u64;
        unsafe { asm!("ld {v}, 0({a})", "fence r, rw", v = out(reg) v, a = in(reg) a, options(nostack, preserves_flags)) };
        v
    }
    // RISC-V orders device and memory accesses separately, so publishing
    // descriptors to a device needs both sides named.
    #[inline(always)]
    pub fn publish() { unsafe { asm!("fence ow, ow", options(nostack, preserves_flags)) } }
    #[inline(always)]
    pub fn ticks() -> u64 { let t: u64; unsafe { asm!("rdtime {}", out(reg) t, options(nomem, nostack, preserves_flags)) }; t }
    #[inline(always)]
    pub fn syscall(op: u64, a: u64, b: u64) -> u64 {
        let r: u64;
        unsafe { asm!("ecall", inlateout("a0") a => r, in("a1") b, in("a7") op, options(nostack)) };
        r
    }
}
#[cfg(sim)]
#[path = "sim_hw.rs"]
pub mod hw;

const SYS_CLOSE: u64 = 1;
const SYS_CALL: u64 = 2;
const SYS_WAIT: u64 = 3;
const SYS_RELEASE: u64 = 4;
const SYS_ACQUIRE: u64 = 5;
const SYS_LEND: u64 = 6;
const SYS_RETIRE: u64 = 7;
const SYS_STREAM: u64 = 8;
const SYS_CLEAN: u64 = 9;
const SYS_INVAL: u64 = 10;
const SYS_ATTENUATE: u64 = 11;
const SYS_MAP: u64 = 12;
const SYS_ATTACH: u64 = 13;
const SYS_MAKE: u64 = 14;
const SYS_SPAWN: u64 = 15;
const SYS_KILL: u64 = 16;
const SYS_SIGNAL: u64 = 17;
const SYS_RECV: u64 = 18;
const SYS_REPLY: u64 = 19;
const SYS_WATCH: u64 = 20;
const SYS_SLEEP: u64 = 21;
const SYS_RAISER: u64 = 22;
const SYS_BADGE: u64 = 23;
const SYS_MINTER: u64 = 24;
const SYS_TRAP: u64 = 25;

// ---- Capabilities ---------------------------------------------------------

/// One entry in this domain's capability table. No constructor is public.
/// `Drop` closes the slot, and no safety property rests on that: a kernel
/// object outlives a forgotten handle, and the kernel's records are what count.
struct Cap { slot: u32 }
impl Drop for Cap { fn drop(&mut self) { hw::syscall(SYS_CLOSE, self.slot as u64, 0); } }
impl Cap { fn into_slot(self) -> u32 { let s = self.slot; core::mem::forget(self); s } }

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Refused {
    Revoked, Busy, Mismatch, Gone, OutOfRange,
    /// A peer's numbers can't be true. CDS 6.9's one reason to end a session.
    Corrupt,
}

// ---- Addresses ------------------------------------------------------------

/// Where a block is mapped in this domain.
pub trait Base: Copy + sealed::Sealed { fn va(self) -> usize; }
mod sealed { pub trait Sealed {} }

/// The static fabric. The generator places each window, so its address is a
/// constant, and a register access needs no pointer at run time.
#[derive(Clone, Copy)]
pub struct Fixed<const VA: usize>(());
impl<const VA: usize> sealed::Sealed for Fixed<VA> {}
impl<const VA: usize> Base for Fixed<VA> { #[inline(always)] fn va(self) -> usize { VA } }
pub trait Static: Base { const THIS: Self; }
impl<const VA: usize> Static for Fixed<VA> { const THIS: Self = Fixed(()); }

type Brand<'id> = PhantomData<fn(&'id ()) -> &'id ()>;
/// Something discovered. Its address arrives at run time and its identity is
/// a brand, so two devices of a class are still two types.
#[derive(Clone, Copy)]
pub struct Found<'id> { va: usize, _id: Brand<'id> }
impl sealed::Sealed for Found<'_> {}
impl Base for Found<'_> { #[inline(always)] fn va(self) -> usize { self.va } }

/// The right to make register views, for one block, for `'l`. Only `Lease`
/// and `Window` make one, and raw pointers make it `!Send` and `!Sync`.
pub struct Mint<'l, B> { base: B, _l: PhantomData<(&'l (), *const ())> }

// ---- Registers ------------------------------------------------------------

pub struct Ro; pub struct Rw; pub struct Wo;
/// A doorbell: writing it tells a device to read memory.
pub struct Bell;
pub trait Readable {} pub trait Writable {}
impl Readable for Ro {} impl Readable for Rw {}
impl Writable for Rw {} impl Writable for Wo {}

/// What a register can return. Every bit pattern must be a valid value, since
/// a device can return any of them.
pub trait Decode: Copy { fn from_raw(v: u32) -> Self; }
/// What may be written to a register. Separate from `Decode`, because on the
/// Q8B some values reset the SoC: such a type has constants and no constructor.
pub trait Encode: Copy { fn raw(self) -> u32; }
impl Decode for u32 { fn from_raw(v: u32) -> u32 { v } }
impl Encode for u32 { fn raw(self) -> u32 { self } }

/// Holds an address, never a reference. A `&T` into device memory would let
/// the compiler add loads of its own, on memory where a load can stop the
/// bus, and which the kernel may unmap at a deadline.
pub struct Reg<'v, B, const OFF: usize, A, T = u32> {
    base: B,
    _v: PhantomData<(&'v (), *const (), A, T)>,
}
impl<'v, B: Base, const OFF: usize, A, T> Reg<'v, B, OFF, A, T> {
    #[inline(always)]
    pub fn of<'l: 'v>(m: &'v Mint<'l, B>) -> Self { Reg { base: m.base, _v: PhantomData } }
}
impl<B: Base, const OFF: usize, A: Readable, T: Decode> Reg<'_, B, OFF, A, T> {
    #[inline(always)]
    pub fn read(&self) -> T { T::from_raw(unsafe { hw::read32::<OFF>(self.base.va()) }) }
}
impl<B: Base, const OFF: usize, A: Writable, T: Encode> Reg<'_, B, OFF, A, T> {
    #[inline(always)]
    pub fn write(&self, v: T) { unsafe { hw::write32::<OFF>(self.base.va(), v.raw()) } }
}
impl<B: Base, const OFF: usize, T: Encode> Reg<'_, B, OFF, Bell, T> {
    #[inline(always)]
    pub fn ring(&self, _: Published, v: T) { unsafe { hw::write32::<OFF>(self.base.va(), v.raw()) } }
}

// ---- The machine, as the generator states it ------------------------------

/// A design. Implemented only by generated code.
/// # Safety
/// `Regs` must offer only accesses this class allows.
pub unsafe trait Class {
    type Regs<'l, B: Base + 'l>;
    fn view<'l, B: Base + 'l>(m: Mint<'l, B>) -> Self::Regs<'l, B>;
}
/// A class placed on the chip. Implemented only by generated code.
/// # Safety
/// `Base` and `ID` must match what the kernel was told for this image.
pub unsafe trait Instance {
    type Class: Class;
    type Base: Static;
    const ID: u32;
    /// How this Master's addresses are written. Most are the IOVA. On the
    /// Q8B a DSP's carry the stream's low bits above bit 32, and without them
    /// its first access hangs the SoC with no SMMU fault.
    #[inline(always)]
    fn device_addr(iova: u64) -> u64 { iova }
}
/// A buffer in coherence state `Self` can be read correctly by instance `I`.
/// Keyed on the instance, not the class: coherence belongs to the path, so
/// one design can differ from chip to chip.
/// # Safety
/// Must be what the description says of `I`, and `I` must be observed to do it.
pub unsafe trait Visible<I> {}
/// A translator the kernel owns stands between this Master and memory, so
/// the kernel can take memory back from it without its driver's word.
/// # Safety
/// Must be true of the running system, not just of the silicon: a stream
/// firmware left in bypass isn't confined.
pub unsafe trait Confined: Instance {}
/// This Master sees the CPU's caches, so memory can be shared with it live.
/// # Safety
/// Must have been observed, as for `Visible`.
pub unsafe trait Snoops: Instance {}
/// `Self` is part of the page group `G`. The MMU can't separate them, so one
/// lease covers them all, and they must live in one domain.
/// # Safety
/// `Base` must lie inside `G`'s window.
pub unsafe trait Within<G: Instance>: Instance {}

// ---- Supply ---------------------------------------------------------------

/// A condition held for this domain. Owned, so it can be kept across calls;
/// the views below borrow it, so none can outlive `release`.
pub struct Lease<I: Instance> { cap: Cap, _i: PhantomData<I> }
pub type Regs<'l, I> = <<I as Instance>::Class as Class>::Regs<'l, <I as Instance>::Base>;

pub enum Event { Line, Call, Quiesce }

impl<I: Instance> Lease<I> {
    /// Asks the holder of a Supply port for the condition. Blocks.
    pub fn acquire(port: &SupplyPort<I>) -> Result<Lease<I>, Refused> {
        match hw::syscall(SYS_ACQUIRE, port.cap.slot as u64, I::ID as u64) {
            0 => Err(Refused::Gone),
            s => Ok(Lease { cap: Cap { slot: s as u32 }, _i: PhantomData }),
        }
    }
    #[inline(always)]
    pub fn window(&self) -> Regs<'_, I> {
        I::Class::view(Mint { base: I::Base::THIS, _l: PhantomData })
    }
    /// A view of one block in this lease's page group.
    #[inline(always)]
    pub fn part<P: Within<I>>(&self) -> Regs<'_, P> {
        P::Class::view(Mint { base: P::Base::THIS, _l: PhantomData })
    }
    pub fn stream(&self) -> Result<Stream<I>, Refused> {
        match hw::syscall(SYS_STREAM, self.cap.slot as u64, 0) {
            0 => Err(Refused::Revoked),
            s => Ok(Stream { cap: Cap { slot: s as u32 }, _i: PhantomData }),
        }
    }
    /// The only place a holder hears a quiesce: a driver that returns on
    /// `Quiesce` has by construction dropped its views before `release`.
    pub fn wait(&self) -> Event {
        match hw::syscall(SYS_WAIT, self.cap.slot as u64, 0) {
            1 => Event::Line,
            2 => Event::Call,
            _ => Event::Quiesce,
        }
    }
    /// Takes the lease by value, so it can't be called with a view alive.
    pub fn release(self) { hw::syscall(SYS_RELEASE, self.cap.into_slot() as u64, 0); }
}

/// The right to ask for `I`'s supply. Survives every power cycle.
pub struct SupplyPort<I> { cap: Cap, _i: PhantomData<I> }

// ---- Memory ---------------------------------------------------------------

pub struct Cached; pub struct Clean;
/// A device may have written it, and the CPU may hold old lines.
pub struct Stale;

/// Memory only this domain can touch. It is never handed out as a `&T` while
/// any other agent can reach it, so these methods live on the states where
/// nothing else can.
pub struct Buffer<C> { cap: Cap, va: usize, words: usize, _c: PhantomData<C> }
impl Buffer<Cached> {
    pub fn fill(&mut self, word: usize, v: u32) -> Result<(), Refused> {
        if word >= self.words { return Err(Refused::OutOfRange) }
        unsafe { ((self.va + word * 4) as *mut u32).write(v) };
        Ok(())
    }
    pub fn peek(&self, word: usize) -> Option<u32> {
        if word >= self.words { return None }
        Some(unsafe { ((self.va + word * 4) as *const u32).read() })
    }
    pub fn clean(self) -> Buffer<Clean> {
        hw::syscall(SYS_CLEAN, self.cap.slot as u64, 0);
        Buffer { cap: self.cap, va: self.va, words: self.words, _c: PhantomData }
    }
}
impl Buffer<Stale> {
    pub fn invalidate(self) -> Buffer<Cached> {
        hw::syscall(SYS_INVAL, self.cap.slot as u64, 0);
        Buffer { cap: self.cap, va: self.va, words: self.words, _c: PhantomData }
    }
}

/// The authority to master memory. Unlike a view it borrows nothing: all it
/// does goes through the kernel, which can answer `Revoked`, so it may be kept
/// or sent to another domain. **Borrows are for what touches silicon directly,
/// `Result` for what goes through the kernel.**
pub struct Stream<I> { cap: Cap, _i: PhantomData<I> }

/// Memory in a Master's hands. The kernel keeps its own record, so a Loan
/// that is dropped or forgotten is a leak: the memory stays lent, and comes
/// back when the stream ends. Nothing unsafe happens.
#[must_use = "dropping a Loan leaks the buffer until the stream ends"]
pub struct Loan<I> { cap: Cap, va: usize, words: usize, iova: u64, _i: PhantomData<I> }

/// Proof that an unconfined Master has stopped reading **one** Loan. Only a
/// class's generated lifecycle can make one, from what the hardware reports.
/// The kernel can't check it: this is rule 9, the driver is trusted for this.
///
/// `'a` is that Loan's borrow, and it is invariant, so `Loan::try_retire`'s
/// higher-ranked closure can't return a proof made for anything else.
pub struct Quiet<'a, I>(PhantomData<(fn(&'a ()) -> &'a (), I)>);

/// An address as Master `I` must be given it. Only a Loan makes one, so it
/// is always for memory the device has, in the form it needs.
#[derive(Clone, Copy)]
#[repr(transparent)]
pub struct DevAddr<I>(u64, PhantomData<I>);
impl<I> DevAddr<I> {
    /// For programming the device, and comparing with what it reports.
    #[inline(always)]
    pub fn value(self) -> u64 { self.0 }
}
// SAFETY: a plain integer. It means something to a device, and by design to
// nothing in another domain, which can only hand it on.
unsafe impl<I: Copy> Wire for DevAddr<I> {}

impl<I: Instance> Stream<I> {
    pub fn lend<C: Visible<I>>(&self, b: Buffer<C>) -> Result<Loan<I>, (Buffer<C>, Refused)> {
        let iova = hw::syscall(SYS_LEND, self.cap.slot as u64, b.cap.slot as u64);
        if iova == 0 { return Err((b, Refused::Revoked)) }
        Ok(Loan { cap: b.cap, va: b.va, words: b.words, iova, _i: PhantomData })
    }
    /// Maps memory for both sides at once. Neither loses it, so neither may
    /// assume it holds still. For a Master that snoops, whose runtime expects
    /// this, as the Q8B's CDSP does: mapped uncached, its graphs fail.
    pub fn share(&self, b: Buffer<Cached>) -> Result<SharedBuf<I>, (Buffer<Cached>, Refused)>
    where I: Snoops,
    {
        let iova = hw::syscall(SYS_LEND, self.cap.slot as u64, b.cap.slot as u64);
        if iova == 0 { return Err((b, Refused::Revoked)) }
        Ok(SharedBuf { _cap: b.cap, va: b.va, words: b.words, iova, _i: PhantomData })
    }
}
impl<I: Instance> Loan<I> {
    #[inline(always)]
    pub fn addr(&self) -> DevAddr<I> { DevAddr(I::device_addr(self.iova), PhantomData) }
    /// For an unconfined Master. The memory comes back on the driver's word,
    /// and `proof` is asked about this Loan and no other. If it can't say,
    /// the Loan comes back too.
    pub fn try_retire<F>(self, proof: F) -> Result<Buffer<Stale>, Loan<I>>
    where F: for<'a> FnOnce(&'a Loan<I>) -> Option<Quiet<'a, I>>,
    {
        if proof(&self).is_some() { Ok(self.take_back()) } else { Err(self) }
    }
    fn take_back(self) -> Buffer<Stale> {
        hw::syscall(SYS_RETIRE, self.cap.slot as u64, 0);
        Buffer { cap: self.cap, va: self.va, words: self.words, _c: PhantomData }
    }
}
impl<I: Confined> Loan<I> {
    /// Takes the memory back from the Master. The kernel unmaps it first, so
    /// a device that wasn't finished faults at the SMMU; no proof that it had
    /// finished is needed. If the stream already ended, this still succeeds.
    pub fn retire(self) -> Buffer<Stale> { self.take_back() }
    /// Hands a finished buffer straight to the next Master, as a GPU does to
    /// a display, with the CPU never touching it. The buffer is as the last
    /// device left it in memory, so the next one must read memory, not caches.
    pub fn pass<J: Instance>(self, to: &Stream<J>) -> Result<Loan<J>, (Loan<I>, Refused)>
    where Clean: Visible<J>,
    {
        let iova = hw::syscall(SYS_LEND, to.cap.slot as u64, self.cap.slot as u64);
        if iova == 0 { return Err((self, Refused::Revoked)) }
        Ok(Loan { cap: self.cap, va: self.va, words: self.words, iova, _i: PhantomData })
    }
}

/// Memory both the CPU and a snooping Master can touch at any time, so there
/// is never a `&T` into it: only copies, one at a time.
pub struct SharedBuf<I> { _cap: Cap, va: usize, words: usize, iova: u64, _i: PhantomData<I> }
impl<I: Instance> SharedBuf<I> {
    pub fn addr(&self) -> DevAddr<I> { DevAddr(I::device_addr(self.iova), PhantomData) }
    pub fn load(&self, word: usize) -> Option<u32> {
        if word >= self.words { return None }
        Some(unsafe { ((self.va + word * 4) as *const u32).read_volatile() })
    }
    pub fn store(&self, word: usize, v: u32) -> Result<(), Refused> {
        if word >= self.words { return Err(Refused::OutOfRange) }
        unsafe { ((self.va + word * 4) as *mut u32).write_volatile(v) };
        Ok(())
    }
}

/// A read-only map of memory another agent writes, on any coherence: the
/// kernel gives it a mapping the writer's path can be seen through, so a
/// reader of a non-snooping GPU's record isn't left with a stale cached line.
/// For records such as the desktop's timelines.
pub struct ReadMap { _cap: Cap, va: usize, words: usize }
impl ReadMap {
    pub fn load32(&self, word: usize) -> Option<u32> {
        if word >= self.words { return None }
        Some(unsafe { ((self.va + word * 4) as *const u32).read_volatile() })
    }
    /// One single-copy access, so a writer's update is seen whole or not at
    /// all, and loads after this one see at least what it saw. `word` must be
    /// even, for the alignment that gives.
    #[inline(always)]
    pub fn load64(&self, word: usize) -> Option<u64> {
        if word % 2 != 0 || word.checked_add(1)? >= self.words { return None }
        Some(unsafe { hw::load64_acquire(self.va + word * 4) })
    }
}

// ---- Memory with several holders ------------------------------------------

/// May be written by whoever holds this.
pub struct Full;
/// A lesser right. There is no way back.
pub struct ReadOnly;
/// Never mapped for a CPU, so no CPU cache can hold a line of it.
pub struct NoCpu;
/// Mapped non-cacheable, so there is no clean to forget.
pub struct Uncached;
/// Cacheable, and shared between CPUs only. CPUs are coherent with each other
/// on every chip here, so sessions pay nothing for it. No Master can see it
/// unless a description says so: nothing is `Visible` here by default.
pub struct Shared;

/// A right on Memory, as the kernel states it on arrival.
pub trait Right: sealed::Sealed { const ID: u64; }
impl sealed::Sealed for Full {}
impl sealed::Sealed for ReadOnly {}
impl Right for Full { const ID: u64 = 0; }
impl Right for ReadOnly { const ID: u64 = 1; }
/// How the CPU may map Memory, as the kernel states it on arrival.
pub trait CpuMap: sealed::Sealed { const ID: u64; }
impl sealed::Sealed for NoCpu {}
impl sealed::Sealed for Uncached {}
impl sealed::Sealed for Shared {}
impl CpuMap for NoCpu { const ID: u64 = 0; }
impl CpuMap for Uncached { const ID: u64 = 1; }
impl CpuMap for Shared { const ID: u64 = 2; }

/// A capability to memory that several domains can hold. The kernel counts
/// holders and Loans, and frees the pages when both reach zero, so it outlives
/// whoever made it. Unlike a `Buffer` it can be attenuated: that is what lets
/// a client and a compositor hold the same frames.
pub struct Memory<R, C> { cap: Cap, words: usize, _r: PhantomData<(R, C)> }
impl<R, C> Memory<R, C> {
    /// Another holder, with fewer rights. Nothing makes an equal one.
    pub fn attenuate(&self) -> Result<Memory<ReadOnly, C>, Refused> {
        match hw::syscall(SYS_ATTENUATE, self.cap.slot as u64, 0) {
            0 => Err(Refused::Revoked),
            s => Ok(Memory { cap: Cap { slot: s as u32 }, words: self.words, _r: PhantomData }),
        }
    }
}
impl<R> Memory<R, Uncached> {
    /// For records another agent writes. Non-cacheable, so a non-snooping
    /// writer is seen. The mapping lasts until this domain closes it, whatever
    /// the memory's other holders do.
    pub fn read_map(&self) -> Result<ReadMap, Refused> {
        let va = hw::syscall(SYS_MAP, self.cap.slot as u64, 0);
        if va == 0 { return Err(Refused::Revoked) }
        let slot = hw::syscall(SYS_MAP, self.cap.slot as u64, 1);
        Ok(ReadMap { _cap: Cap { slot: slot as u32 }, va: va as usize, words: self.words })
    }
}
impl Memory<Full, Shared> {
    /// This side of a Link: the one page it writes.
    pub fn map_mine(&self) -> Result<Mine, Refused> {
        match hw::syscall(SYS_MAP, self.cap.slot as u64, 3) {
            0 => Err(Refused::Revoked),
            va => Ok(Mine { va: va as usize, words: self.words }),
        }
    }
}
impl Memory<ReadOnly, Shared> {
    /// The peer's side of a Link. The translation is read-only, so whatever
    /// the peer does, it is this side's numbers that can't be touched.
    pub fn map_theirs(&self) -> Result<Theirs, Refused> {
        match hw::syscall(SYS_MAP, self.cap.slot as u64, 4) {
            0 => Err(Refused::Revoked),
            va => Ok(Theirs { va: va as usize, words: self.words }),
        }
    }
}
impl Memory<Full, Uncached> {
    /// For a software client. Masters may be reading this as it's written:
    /// that is the point of a pool, and only the pixels are at stake.
    pub fn write_map(&self) -> Result<Canvas, Refused> {
        let va = hw::syscall(SYS_MAP, self.cap.slot as u64, 2);
        if va == 0 { return Err(Refused::Revoked) }
        Ok(Canvas { va: va as usize, words: self.words })
    }
}

pub struct Canvas { va: usize, words: usize }
impl Canvas {
    pub fn store(&self, word: usize, v: u32) -> Result<(), Refused> {
        if word >= self.words { return Err(Refused::OutOfRange) }
        unsafe { ((self.va + word * 4) as *mut u32).write_volatile(v) };
        Ok(())
    }
}

/// A Master's long-lived hold on `Memory`: one of many Loans on it, made once
/// per Stream and off the frame path. Which Master owns a frame at any moment
/// is a user protocol's business. The kernel's promise is only that the pages
/// outlive every Master that can reach them.
#[must_use = "dropping this leaks the hold until the stream ends"]
pub struct Attached<I> { cap: Cap, _i: PhantomData<I> }

impl<I: Instance> Stream<I> {
    /// Attaches for reading. On a confined Master the translator enforces it.
    pub fn attach<R, C: Visible<I>>(&self, m: &Memory<R, C>) -> Result<Attached<I>, Refused> {
        self.attach_as(m, 0)
    }
    /// Attaches for writing, which needs the right to write.
    pub fn attach_rw<C: Visible<I>>(&self, m: &Memory<Full, C>) -> Result<Attached<I>, Refused> {
        self.attach_as(m, 1)
    }
    fn attach_as<R, C>(&self, m: &Memory<R, C>, write: u64) -> Result<Attached<I>, Refused> {
        match hw::syscall(SYS_ATTACH, self.cap.slot as u64, m.cap.slot as u64 | write << 32) {
            0 => Err(Refused::Revoked),
            s => Ok(Attached { cap: Cap { slot: s as u32 }, _i: PhantomData }),
        }
    }
}
impl<I: Confined> Attached<I> {
    /// The kernel unmaps first, as with `Loan::retire`.
    pub fn detach(self) { hw::syscall(SYS_RETIRE, self.cap.into_slot() as u64, 0); }
}
impl<I: Instance> Attached<I> {
    /// For an unconfined Master. The proof says this memory is out of the
    /// Master's own tables, which is a much weaker thing than idle: it is
    /// needed once, at teardown, not per frame.
    pub fn try_detach<F>(self, proof: F) -> Result<(), Attached<I>>
    where F: for<'a> FnOnce(&'a Attached<I>) -> Option<Quiet<'a, I>>,
    {
        if proof(&self).is_some() {
            hw::syscall(SYS_RETIRE, self.cap.into_slot() as u64, 0);
            Ok(())
        } else { Err(self) }
    }
}

// ---- Rings ----------------------------------------------------------------

/// Proof that descriptors are visible to the device. `ring` consumes it.
pub struct Published(());

/// Memory shared with a device or a peer. It can change under us, so a `&T`
/// into it would be undefined behaviour, and a checked value could change
/// after the check. `take` copies out, once.
///
/// Bounded. `head` and `tail` count without wrapping at `cap`, and a slot is
/// a count modulo `cap`, so the peer's position can be checked by arithmetic.
pub struct Ring<T> { va: usize, cap: u32, head: u32, tail: u32, _t: PhantomData<T> }
impl<T: Wire> Ring<T> {
    /// `Busy` when full: nothing is overwritten and nothing grows.
    pub fn push(&mut self, t: T) -> Result<Published, Refused> {
        if self.head.wrapping_sub(self.tail) >= self.cap { return Err(Refused::Busy) }
        let dst = (self.va + (self.head % self.cap) as usize * size_of::<T>()) as *mut T;
        unsafe { dst.write_volatile(t) };
        self.head = self.head.wrapping_add(1);
        hw::publish();
        Ok(Published(()))
    }
    /// Takes a consumer's position, which a peer wrote and may have made up.
    /// It must lie between what was consumed and what was produced.
    pub fn consumed(&mut self, upto: u32) -> Result<(), Refused> {
        if upto.wrapping_sub(self.tail) > self.head.wrapping_sub(self.tail) { return Err(Refused::Mismatch) }
        self.tail = upto;
        Ok(())
    }
    /// Copies out the entry at count `i`. An index from a peer is reduced to
    /// a slot, so a hostile one reads the wrong entry of this ring, never
    /// anything else. The caller validates what it gets, as with any `Wire`.
    pub fn take(&self, i: u32) -> T {
        unsafe { ((self.va + (i % self.cap) as usize * size_of::<T>()) as *const T).read_volatile() }
    }
}

// ---- Links ----------------------------------------------------------------

/// This side's page of a Link, mapped writable.
pub struct Mine { va: usize, words: usize }
#[cfg(sim)]
impl Mine { /// For the sim's hostile peer, whose pen this is.
    pub fn addr(&self) -> *mut u32 { self.va as *mut u32 } }
/// The peer's page, mapped read-only.
pub struct Theirs { va: usize, words: usize }

const AT_HEAD: usize = 0;
const AT_TAIL: usize = 16;
const AT_WANT_DATA: usize = 32;
const AT_WANT_SPACE: usize = 48;
const AT_CELLS: usize = 64;

/// A session's bounded channel, both ways, on two pages. Each side writes only
/// its own page: its outgoing cells, how far it has sent, how far it has read,
/// and whether it is asleep. The peer maps that page read-only, so a hostile
/// peer can't write these numbers, only lie in its own, and those are checked.
/// What this side believes is held here, never read back from shared memory.
pub struct Link<Out, In> {
    mine: usize, theirs: usize, out_cap: u32, in_cap: u32,
    head: u32, tail: u32,
    _t: PhantomData<(Out, In, *const ())>,
}
fn word(va: usize, at: usize) -> *mut u32 { (va + at * 4) as *mut u32 }
fn get(va: usize, at: usize) -> u32 {
    // SAFETY: `at` is a constant inside a page `open` measured, and a load
    // can't be undefined however the peer races it: this is an atomic.
    unsafe { AtomicU32::from_ptr(word(va, at)).load(Ordering::Acquire) }
}
fn put(va: usize, at: usize, v: u32) {
    // SAFETY: as `get`, on a page only this side writes.
    unsafe { AtomicU32::from_ptr(word(va, at)).store(v, Ordering::Release) }
}
impl<Out: Wire, In: Wire> Link<Out, In> {
    /// Capacities are powers of two, so a count that wraps stays on its slot.
    /// Both sides have to agree, and one that doesn't only garbles itself.
    pub fn open(mine: Mine, theirs: Theirs, out_cap: u32, in_cap: u32) -> Result<Self, Refused> {
        let fits = |cap: u32, size: usize, words: usize| cap.is_power_of_two()
            && (cap as usize).checked_mul(size).is_some_and(|b| b.div_ceil(4) + AT_CELLS <= words);
        if !fits(out_cap, size_of::<Out>(), mine.words) || !fits(in_cap, size_of::<In>(), theirs.words) {
            return Err(Refused::OutOfRange)
        }
        Ok(Link { mine: mine.va, theirs: theirs.va, out_cap, in_cap, head: 0, tail: 0, _t: PhantomData })
    }
    /// How many more can be sent now. A message of several cells needs to know
    /// first, because it has to go whole.
    pub fn room(&self) -> Result<u32, Refused> {
        let used = self.head.wrapping_sub(get(self.theirs, AT_TAIL));
        if used > self.out_cap { return Err(Refused::Corrupt) }
        Ok(self.out_cap - used)
    }
    pub fn capacity(&self) -> u32 { self.out_cap }
    /// `Busy` when full. Raises the peer only if it said it was asleep.
    pub fn send(&mut self, t: Out, peer: &Raiser) -> Result<(), Refused> {
        let read = get(self.theirs, AT_TAIL);
        let used = self.head.wrapping_sub(read);
        if used > self.out_cap { return Err(Refused::Corrupt) }
        if used == self.out_cap { return Err(Refused::Busy) }
        let at = self.mine + AT_CELLS * 4 + (self.head & (self.out_cap - 1)) as usize * size_of::<Out>();
        // SAFETY: the slot is inside the page, by `open`, and only we write it.
        unsafe { (at as *mut Out).write_volatile(t) };
        self.head = self.head.wrapping_add(1);
        put(self.mine, AT_HEAD, self.head);
        // Our head before their flag: this fence and the one in `sleep_on_*`
        // are what stop both sides going to sleep at once.
        fence(Ordering::SeqCst);
        if get(self.theirs, AT_WANT_DATA) != 0 { peer.raise() }
        Ok(())
    }
    /// Copies the next message out, once. `None` when there's nothing.
    pub fn recv(&mut self, peer: &Raiser) -> Result<Option<In>, Refused> {
        let sent = get(self.theirs, AT_HEAD);
        let ready = sent.wrapping_sub(self.tail);
        if ready > self.in_cap { return Err(Refused::Corrupt) }
        if ready == 0 { return Ok(None) }
        let at = self.theirs + AT_CELLS * 4 + (self.tail & (self.in_cap - 1)) as usize * size_of::<In>();
        // SAFETY: the slot is inside the page, by `open`, and `In` is `Wire`,
        // so whatever the peer wrote, even half-written, is a valid value.
        let v = unsafe { (at as *const In).read_volatile() };
        self.tail = self.tail.wrapping_add(1);
        put(self.mine, AT_TAIL, self.tail);
        fence(Ordering::SeqCst);
        if get(self.theirs, AT_WANT_SPACE) != 0 { peer.raise() }
        Ok(Some(v))
    }
    /// Says this side is about to sleep for data, then looks once more. `true`
    /// means it is safe to `wait`. Anything sent after this raises.
    pub fn sleep_on_data(&mut self) -> Result<bool, Refused> {
        put(self.mine, AT_WANT_DATA, 1);
        fence(Ordering::SeqCst);
        let ready = get(self.theirs, AT_HEAD).wrapping_sub(self.tail);
        if ready > self.in_cap { return Err(Refused::Corrupt) }
        if ready != 0 { put(self.mine, AT_WANT_DATA, 0) }
        Ok(ready == 0)
    }
    /// The same, for room to send.
    pub fn sleep_on_space(&mut self) -> Result<bool, Refused> { self.sleep_on_room(1) }
    /// The same, for room for `need` at once: a message goes whole, so one free
    /// cell can be no use. Every read raises while this is set, so a sleeper may
    /// wake with too little, and asks again.
    pub fn sleep_on_room(&mut self, need: u32) -> Result<bool, Refused> {
        put(self.mine, AT_WANT_SPACE, 1);
        fence(Ordering::SeqCst);
        let used = self.head.wrapping_sub(get(self.theirs, AT_TAIL));
        if used > self.out_cap { return Err(Refused::Corrupt) }
        let short = self.out_cap - used < need;
        if !short { put(self.mine, AT_WANT_SPACE, 0) }
        Ok(short)
    }
    /// Awake again.
    pub fn awake(&mut self) { put(self.mine, AT_WANT_DATA, 0); put(self.mine, AT_WANT_SPACE, 0); }
}

// ---- Messages -------------------------------------------------------------

/// Data that means the same in any domain, valid for any bit pattern.
/// # Safety
/// Holds no address, and every bit pattern is a valid value. Use `wire!`.
pub unsafe trait Wire: Copy {}
unsafe impl Wire for u32 {}
unsafe impl Wire for u64 {}
// SAFETY: an array of Wire has no padding between elements and no invalid value.
unsafe impl<T: Wire, const N: usize> Wire for [T; N] {}

/// Generated from an interface description in the real thing.
///
/// The `unsafe impl` below is *not* flagged by `forbid(unsafe_code)` in the
/// calling crate, since it comes from a macro in another crate. So these two
/// checks are all that stands behind it. Padding counts: the kernel copies
/// bytes, and padding is whatever was on the sender's stack.
#[macro_export]
macro_rules! wire {
    (struct $n:ident { $($f:ident : $t:ty),* $(,)? }) => {
        #[derive(Clone, Copy)] #[repr(C)] pub struct $n { $(pub $f: $t),* }
        const _: () = {
            const fn is_wire<T: $crate::Wire>() {}
            $(is_wire::<$t>();)*
            assert!(size_of::<$n>() == 0 $(+ size_of::<$t>())*, "a Wire struct has padding");
        };
        // SAFETY: every field is Wire, and there is no padding.
        unsafe impl $crate::Wire for $n {}
    };
}

/// How many capabilities a message can carry. CDS 6.5 keeps this small: a
/// bulk transfer is a Memory, not a list.
pub const GIFTS: usize = 3;

/// What crosses in `call`, `recv` and `reply`. The kernel fills in `kinds` and
/// `tags` from its own records, so what a sender says doesn't count.
#[repr(C)]
pub struct Carry {
    pub data: usize, pub len: usize, pub badge: u64, pub n: u32, pub reply: u32,
    pub caps: [u32; GIFTS], pub kinds: [u32; GIFTS], pub tags: [u64; GIFTS],
}
impl Carry {
    fn new(data: usize, len: usize) -> Carry {
        Carry { data, len, badge: 0, n: 0, reply: 0, caps: [0; GIFTS], kinds: [0; GIFTS], tags: [0; GIFTS] }
    }
}
const KIND_STREAM: u32 = 1;
const KIND_MEMORY: u32 = 2;
const KIND_ENDPOINT: u32 = 3;
const KIND_RAISER: u32 = 4;
const KIND_MINT: u32 = 5;

/// One capability that can move. Sealed: the kernel's kinds are the list.
pub trait One: sealed::Sealed + Sized {
    fn slot(&self) -> u32;
    fn sent(self);
    fn claim(r: Received) -> Result<Self, Received>;
}
/// What a message can carry: nothing, one to three, or one that may be absent.
pub trait Give: sealed::Sealed + Sized {
    fn count(&self) -> u32;
    fn slots(&self, into: &mut [u32; GIFTS]);
    /// The kernel took them: nothing here closes them now.
    fn sent(self);
    /// Claims what arrived. On a mismatch what arrived is closed, and the
    /// caller answers with the error: nothing a peer sends can wedge a server.
    fn claim(c: &Carry) -> Result<Self, Refused>;
}
fn arrival(c: &Carry, i: usize) -> Received { Received { cap: Cap { slot: c.caps[i] }, kind: c.kinds[i], tag: c.tags[i] } }
impl sealed::Sealed for () {}
impl Give for () {
    fn count(&self) -> u32 { 0 }
    fn slots(&self, _: &mut [u32; GIFTS]) {}
    fn sent(self) {}
    fn claim(c: &Carry) -> Result<(), Refused> {
        for i in 0..(c.n as usize).min(GIFTS) { drop(arrival(c, i)) }
        if c.n == 0 { Ok(()) } else { Err(Refused::Mismatch) }
    }
}
impl<T: One> Give for T {
    fn count(&self) -> u32 { 1 }
    fn slots(&self, into: &mut [u32; GIFTS]) { into[0] = self.slot() }
    fn sent(self) { One::sent(self) }
    fn claim(c: &Carry) -> Result<T, Refused> {
        for i in 1..(c.n as usize).min(GIFTS) { drop(arrival(c, i)) }
        if c.n != 1 { return Err(Refused::Mismatch) }
        T::claim(arrival(c, 0)).map_err(|_| Refused::Mismatch)
    }
}
impl<A: One, B: One> sealed::Sealed for (A, B) {}
impl<A: One, B: One> Give for (A, B) {
    fn count(&self) -> u32 { 2 }
    fn slots(&self, into: &mut [u32; GIFTS]) { into[0] = self.0.slot(); into[1] = self.1.slot() }
    fn sent(self) { One::sent(self.0); One::sent(self.1) }
    fn claim(c: &Carry) -> Result<(A, B), Refused> {
        if c.n != 2 { for i in 0..(c.n as usize).min(GIFTS) { drop(arrival(c, i)) } return Err(Refused::Mismatch) }
        let (a, b) = (A::claim(arrival(c, 0)), B::claim(arrival(c, 1)));
        match (a, b) { (Ok(a), Ok(b)) => Ok((a, b)), _ => Err(Refused::Mismatch) }
    }
}
impl<A: One, B: One, C: One> sealed::Sealed for (A, B, C) {}
impl<A: One, B: One, C: One> Give for (A, B, C) {
    fn count(&self) -> u32 { 3 }
    fn slots(&self, into: &mut [u32; GIFTS]) { into[0] = self.0.slot(); into[1] = self.1.slot(); into[2] = self.2.slot() }
    fn sent(self) { One::sent(self.0); One::sent(self.1); One::sent(self.2) }
    fn claim(c: &Carry) -> Result<(A, B, C), Refused> {
        if c.n != 3 { for i in 0..(c.n as usize).min(GIFTS) { drop(arrival(c, i)) } return Err(Refused::Mismatch) }
        let (a, b, d) = (A::claim(arrival(c, 0)), B::claim(arrival(c, 1)), C::claim(arrival(c, 2)));
        match (a, b, d) { (Ok(a), Ok(b), Ok(d)) => Ok((a, b, d)), _ => Err(Refused::Mismatch) }
    }
}
impl<T: One> sealed::Sealed for Option<T> {}
impl<T: One> Give for Option<T> {
    fn count(&self) -> u32 { self.is_some() as u32 }
    fn slots(&self, into: &mut [u32; GIFTS]) { if let Some(t) = self { into[0] = t.slot() } }
    fn sent(self) { if let Some(t) = self { One::sent(t) } }
    fn claim(c: &Carry) -> Result<Option<T>, Refused> {
        if c.n == 0 { return Ok(None) }
        <T as Give>::claim(c).map(Some)
    }
}
impl sealed::Sealed for Received {}
/// Any capability, unclaimed. This is how a session deposits one, and how a
/// proxy forwards one with no schema (CDS 6.5).
impl One for Received {
    fn slot(&self) -> u32 { self.cap.slot }
    fn sent(self) { self.cap.into_slot(); }
    fn claim(r: Received) -> Result<Self, Received> { Ok(r) }
}
impl<P> sealed::Sealed for Minter<P> {}
impl<P: Protocol> One for Minter<P> {
    fn slot(&self) -> u32 { self.cap.slot }
    fn sent(self) { self.cap.into_slot(); }
    fn claim(r: Received) -> Result<Self, Received> {
        if r.kind != KIND_MINT || r.tag != P::ID { return Err(r) }
        Ok(Minter { cap: r.cap, _p: PhantomData })
    }
}
impl<P> sealed::Sealed for Endpoint<P> {}
impl<P: Protocol> One for Endpoint<P> {
    fn slot(&self) -> u32 { self.cap.slot }
    fn sent(self) { self.cap.into_slot(); }
    fn claim(r: Received) -> Result<Self, Received> {
        if r.kind != KIND_ENDPOINT || r.tag != P::ID { return Err(r) }
        Ok(Endpoint { cap: r.cap, _p: PhantomData })
    }
}
impl sealed::Sealed for Raiser {}
impl One for Raiser {
    fn slot(&self) -> u32 { self.cap.slot }
    fn sent(self) { self.cap.into_slot(); }
    fn claim(r: Received) -> Result<Self, Received> {
        if r.kind != KIND_RAISER { return Err(r) }
        Ok(Raiser { cap: r.cap })
    }
}
impl<R, C> sealed::Sealed for Memory<R, C> {}
impl<R: Right, C: CpuMap> One for Memory<R, C> {
    fn slot(&self) -> u32 { self.cap.slot }
    fn sent(self) { self.cap.into_slot(); }
    fn claim(r: Received) -> Result<Self, Received> {
        // The size is in the top of the tag: the kernel's word, not the peer's.
        if r.kind != KIND_MEMORY || r.tag & 0xff != R::ID | C::ID << 4 { return Err(r) }
        Ok(Memory { words: (r.tag >> 8) as usize, cap: r.cap, _r: PhantomData })
    }
}
impl<I> sealed::Sealed for Stream<I> {}
impl<I: Instance> One for Stream<I> {
    fn slot(&self) -> u32 { self.cap.slot }
    fn sent(self) { self.cap.into_slot(); }
    fn claim(r: Received) -> Result<Self, Received> { r.claim_stream() }
}

/// `ID` is what an Endpoint is made with, and what `claim` compares, so a peer
/// can't pass off one protocol's Endpoint as another's. Generated from the
/// interface's descriptor in the real thing (CDS 6.21).
pub trait Protocol { const ID: u64; type Req: Wire; type Rep: Wire; type Gives: Give; type Gets: Give; }

pub struct Endpoint<P> { cap: Cap, _p: PhantomData<P> }
impl<P: Protocol> Endpoint<P> {
    /// Blocks for the answer. On failure the gift comes back, because the
    /// kernel left it in this domain's slot. `Busy` means there's no slot to
    /// take a reply's gift: a call fails here, so a reply never can.
    pub fn call(&self, req: P::Req, give: P::Gives) -> Result<(P::Rep, P::Gets), Failed<P::Gives>> {
        // SAFETY: `Wire` means any bit pattern is valid, zero included.
        let mut rep: P::Rep = unsafe { core::mem::zeroed() };
        let mut out = Carry::new(&req as *const _ as usize, size_of::<P::Req>());
        out.n = give.count();
        give.slots(&mut out.caps);
        let mut back = Carry::new(&mut rep as *mut _ as usize, size_of::<P::Rep>());
        let pair = [&mut out as *mut Carry as usize, &mut back as *mut Carry as usize];
        match hw::syscall(SYS_CALL, self.cap.slot as u64, &pair as *const _ as u64) {
            0 => Err(Failed { why: Refused::Gone, gift: Some(give) }),
            2 => Err(Failed { why: Refused::Busy, gift: Some(give) }),
            _ => {
                give.sent();
                // Ours has gone by now, so a bad reply can't hand it back.
                P::Gets::claim(&back).map(|g| (rep, g)).map_err(|why| Failed { why, gift: None })
            }
        }
    }
}
/// A failed call. `gift` is what was sent, if it never left: if the server
/// took it and then answered wrongly, it's gone, and that is the server's act.
pub struct Failed<G> { pub why: Refused, pub gift: Option<G> }

/// A call taken off an Endpoint. `gift` is a `Result` because the server must
/// answer whatever arrived. Dropping `reply` answers `Gone`, and if the domain
/// dies first the kernel does: the caller never depends on this `Drop`.
pub struct Incoming<P: Protocol> { pub req: P::Req, pub gift: Result<P::Gives, Refused>, pub reply: Reply<P>, pub badge: u64 }
pub struct Reply<P> { cap: Cap, _p: PhantomData<P> }
impl<P: Protocol> Reply<P> {
    /// By value, so it can't be answered twice. `Gone` means the caller has
    /// died, and the gift comes back: it never reached anyone.
    pub fn send(self, rep: P::Rep, give: P::Gets) -> Result<(), (Refused, P::Gets)> {
        let mut out = Carry::new(&rep as *const _ as usize, size_of::<P::Rep>());
        out.n = give.count();
        give.slots(&mut out.caps);
        let slot = self.cap.into_slot();
        match hw::syscall(SYS_REPLY, slot as u64, &out as *const _ as u64) {
            0 => Err((Refused::Gone, give)),
            _ => { give.sent(); Ok(()) }
        }
    }
}

/// A capability as it arrives: the kernel states what it really is. Types
/// don't cross a domain boundary, so the receiver has to claim it.
pub struct Received { cap: Cap, kind: u32, tag: u64 }
impl Received {
    /// Claims this as `T`, or hands it back.
    pub fn claim<T: One>(self) -> Result<T, Received> { T::claim(self) }
    pub fn claim_stream<I: Instance>(self) -> Result<Stream<I>, Received> {
        if self.kind != KIND_STREAM || self.tag != I::ID as u64 { return Err(self) }
        Ok(Stream { cap: self.cap, _i: PhantomData })
    }
}

// ---- The one wait ---------------------------------------------------------

/// A moment on the system clock, in nanoseconds. Never goes backwards.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub struct Instant(pub u64);
impl Instant { pub fn after(self, ns: u64) -> Instant { Instant(self.0.saturating_add(ns)) } }

/// The system clock, read with no system call. `scale` comes from the kernel,
/// as nanoseconds per tick in 32.32 fixed point.
pub struct Clock { scale: u64 }
impl Clock {
    pub fn now(&self) -> Instant { Instant(((hw::ticks() as u128 * self.scale as u128) >> 32) as u64) }
}

/// Why something is ready. Decoded from what the kernel wrote, so an unknown
/// value can't be undefined: see `Ready::why`.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Why { Raised, Line, Call, Quiesce, NoSenders, Exited, ServerGone, Unknown }

/// One ready source. Plain numbers, because a kernel writes this.
#[derive(Clone, Copy)]
#[repr(C)]
pub struct Ready { pub key: u64, why: u64 }
impl Ready {
    pub const NONE: Ready = Ready { key: 0, why: 0 };
    pub fn why(&self) -> Why {
        match self.why { 1 => Why::Raised, 2 => Why::Line, 3 => Why::Call, 4 => Why::Quiesce, 5 => Why::NoSenders, 6 => Why::Exited, 7 => Why::ServerGone, _ => Why::Unknown }
    }
}

/// Something a WaitSet can watch. Sealed, because the kernel's list is fixed.
pub trait Source: sealed::Sealed { fn source(&self) -> (u32, u32); }
impl sealed::Sealed for Signal {}
impl Source for Signal { fn source(&self) -> (u32, u32) { (self.cap.slot, 1) } }
impl<P> sealed::Sealed for Server<P> {}
impl<P> Source for Server<P> { fn source(&self) -> (u32, u32) { (self.cap.slot, 3) } }
/// The moment the last client capability to an Endpoint closes, for any reason.
pub struct Senders<'s, P>(&'s Server<P>);
impl<P> sealed::Sealed for Senders<'_, P> {}
impl<P> Source for Senders<'_, P> { fn source(&self) -> (u32, u32) { (self.0.cap.slot, 5) } }
/// The moment an Endpoint's server goes, for a client that makes no calls: a
/// session runs on its Link, and has nothing to fail. CDS 16.5 rests on this.
pub struct Served<'e, P>(&'e Endpoint<P>);
impl<P> sealed::Sealed for Served<'_, P> {}
impl<P> Source for Served<'_, P> { fn source(&self) -> (u32, u32) { (self.0.cap.slot, 7) } }
impl<P> Endpoint<P> { pub fn served(&self) -> Served<'_, P> { Served(self) } }
impl sealed::Sealed for Child {}
impl Source for Child { fn source(&self) -> (u32, u32) { (self.cap.slot, 6) } }
impl<I> sealed::Sealed for Lease<I> where I: Instance {}
impl<I: Instance> Source for Lease<I> { fn source(&self) -> (u32, u32) { (self.cap.slot, 4) } }

/// Everything a thread can block on, in one wait. A member is queued at most
/// once, because a source coalesces, so the queue can't outgrow its capacity,
/// and that was paid for when this was made. Nothing can run out when an
/// interrupt arrives. A timer isn't a source: `wait` takes a deadline, and a
/// program's timers are a heap in its own memory.
pub struct WaitSet { cap: Cap }
/// Membership. Dropping it leaves the set, and takes any queued entry with it.
pub struct Watch { _cap: Cap }
#[repr(C)]
pub struct WatchArgs { pub set: u32, pub source: u32, pub class: u32, pub key: u64 }
#[repr(C)]
pub struct SleepArgs { pub until: u64, pub out: usize, pub n: usize }
impl WaitSet {
    /// `Busy` when the set is at the capacity it was paid for.
    pub fn watch(&self, s: &impl Source, key: u64) -> Result<Watch, Refused> {
        let (source, class) = s.source();
        let a = WatchArgs { set: self.cap.slot, source, class, key };
        match hw::syscall(SYS_WATCH, &a as *const _ as u64, 0) {
            0 => Err(Refused::Busy),
            w => Ok(Watch { _cap: Cap { slot: w as u32 } }),
        }
    }
    /// Blocks until something is ready or `until` passes, and returns how many
    /// of `out` it filled. Zero means the deadline passed.
    pub fn wait(&self, until: Option<Instant>, out: &mut [Ready]) -> usize {
        let a = SleepArgs { until: until.map_or(u64::MAX, |i| i.0), out: out.as_mut_ptr() as usize, n: out.len() };
        (hw::syscall(SYS_SLEEP, self.cap.slot as u64, &a as *const _ as u64) as usize).min(out.len())
    }
}

// ---- Making things at run time --------------------------------------------

/// May make kernel objects but not domains.
pub struct Plain;
/// May make domains too.
pub struct CanSpawn;

/// This domain's capability to itself, and with it its budget. Nothing is made
/// without one, so there's no ambient authority, and everything made is paid
/// for here: there is no kernel heap to run out of.
pub struct Own<R> { cap: Cap, _r: PhantomData<R> }

/// "Look now", with no payload.
pub struct Signal { cap: Cap }
impl Signal {
    pub fn raise(&self) { hw::syscall(SYS_SIGNAL, self.cap.slot as u64, 0); }
    /// A capability that can raise this and do nothing else, to give a peer.
    pub fn raiser(&self) -> Result<Raiser, Refused> {
        match hw::syscall(SYS_RAISER, self.cap.slot as u64, 0) {
            0 => Err(Refused::Revoked),
            s => Ok(Raiser { cap: Cap { slot: s as u32 } }),
        }
    }
}
/// The raising half of a Signal. It can't be waited on or watched.
pub struct Raiser { cap: Cap }
impl Raiser { pub fn raise(&self) { hw::syscall(SYS_SIGNAL, self.cap.slot as u64, 0); } }

/// The right to make badged client capabilities, and nothing else.
pub struct Minter<P> { cap: Cap, _p: PhantomData<P> }
impl<P: Protocol> Minter<P> {
    pub fn mint(&self, badge: u64) -> Result<Endpoint<P>, Refused> {
        match hw::syscall(SYS_BADGE, self.cap.slot as u64, badge) {
            0 => Err(Refused::Revoked),
            s => Ok(Endpoint { cap: Cap { slot: s as u32 }, _p: PhantomData }),
        }
    }
}

/// The receiving end of an Endpoint.
pub struct Server<P> { cap: Cap, _p: PhantomData<P> }
impl<P: Protocol> Server<P> {
    /// Blocks for a call. `Busy` means this domain's table has no room for
    /// the gift: the call stays queued until there is.
    pub fn recv(&self) -> Result<Incoming<P>, Refused> {
        self.take(0).and_then(|c| c.ok_or(Refused::Gone))
    }
    /// The next call if there is one. This is the one to use after a wait. A
    /// wake is an edge, not a count: two calls can make one wake, and a call
    /// withdrawn by its caller's death leaves a wake with nothing behind it. So
    /// take until `None`, and never `recv` on a wake: it can block for ever.
    pub fn try_recv(&self) -> Result<Option<Incoming<P>>, Refused> { self.take(1) }
    fn take(&self, poll: u64) -> Result<Option<Incoming<P>>, Refused> {
        // SAFETY: `Wire` means any bit pattern is valid, zero included.
        let mut req: P::Req = unsafe { core::mem::zeroed() };
        let mut c = Carry::new(&mut req as *mut _ as usize, size_of::<P::Req>());
        match hw::syscall(SYS_RECV, self.cap.slot as u64 | poll << 32, &mut c as *mut _ as u64) {
            0 => Err(Refused::Gone),
            2 => Err(Refused::Busy),
            3 => Ok(None),
            _ => Ok(Some(Incoming { req, gift: P::Gives::claim(&c), badge: c.badge, reply: Reply { cap: Cap { slot: c.reply }, _p: PhantomData } })),
        }
    }
    #[cfg(sim)]
    pub fn slot(&self) -> u32 { self.cap.slot }
    /// A client capability carrying `badge`, which the kernel delivers on each
    /// call. The caller can't choose or change it: a badge is set once, here.
    pub fn badged(&self, badge: u64) -> Result<Endpoint<P>, Refused> {
        match hw::syscall(SYS_BADGE, self.cap.slot as u64, badge) {
            0 => Err(Refused::Revoked),
            s => Ok(Endpoint { cap: Cap { slot: s as u32 }, _p: PhantomData }),
        }
    }
    /// The right to badge, to give to whoever vouches for clients: Session
    /// Authority, which attests AppIdentity (CDS 3.6, 5.2).
    pub fn minter(&self) -> Result<Minter<P>, Refused> {
        match hw::syscall(SYS_MINTER, self.cap.slot as u64, 0) {
            0 => Err(Refused::Revoked),
            s => Ok(Minter { cap: Cap { slot: s as u32 }, _p: PhantomData }),
        }
    }
    /// For watching this Endpoint's last client go.
    pub fn senders(&self) -> Senders<'_, P> { Senders(self) }
}

/// The right to call firmware, for the one function the manifest named. It takes
/// no number, so it can't be aimed at another. A server holds this, and clients
/// call the server: they can't tell a Call that lands on firmware (rule 4).
pub struct Trap { cap: Cap }
impl Trap { pub fn call(&self) -> u64 { hw::syscall(SYS_TRAP, self.cap.slot as u64, 0) } }

/// The right to kill one child. It can't be copied or sent: only a domain's
/// parent can end it. Dropping it gives the right up, and the child runs on.
pub struct Child { cap: Cap }
impl Child {
    /// Ends the child and all it descends to. Their budgets come back here,
    /// bar anything an unconfined Master still holds, whose charge moves here
    /// and is refunded when that Master stops.
    pub fn kill(self) { hw::syscall(SYS_KILL, self.cap.into_slot() as u64, 0); }
}

impl<R> Own<R> {
    fn make(&self, kind: u64, arg: u64) -> Result<Cap, Refused> {
        match hw::syscall(SYS_MAKE, self.cap.slot as u64 | kind << 32, arg) {
            0 => Err(Refused::Busy),
            s => Ok(Cap { slot: s as u32 }),
        }
    }
    pub fn signal(&self) -> Result<Signal, Refused> { Ok(Signal { cap: self.make(0, 0)? }) }
    /// Paid for here: `capacity` members, and a ready queue that long.
    pub fn wait_set(&self, capacity: u32) -> Result<WaitSet, Refused> { Ok(WaitSet { cap: self.make(3, capacity as u64)? }) }
    /// Memory for a Link's page, which this domain pays for: the client funds
    /// its own side of a session (CDS 5.11).
    pub fn shared(&self, words: usize) -> Result<Memory<Full, Shared>, Refused> {
        Ok(Memory { cap: self.make(4, words as u64)?, words, _r: PhantomData })
    }
    /// Both ends, typed by one protocol, so they can't disagree.
    pub fn endpoint<P: Protocol>(&self) -> Result<(Endpoint<P>, Server<P>), Refused> {
        let client = self.make(1, P::ID)?;
        Ok((Endpoint { cap: client, _p: PhantomData }, Server { cap: self.make(2, P::ID)?, _p: PhantomData }))
    }
}
impl Own<CanSpawn> {
    /// Starts `image` as a child, moving `budget` units out of this domain's
    /// budget. `boot` is all it gets: an application has no generated grants,
    /// and asks over this for whatever it needs.
    pub fn spawn<R, C, P: Protocol>(&self, image: &Memory<R, C>, budget: u32, boot: Endpoint<P>) -> Result<Child, Refused> {
        let slot = boot.cap.into_slot() as u64;
        match hw::syscall(SYS_SPAWN, image.cap.slot as u64 | slot << 32, budget as u64) {
            0 => Err(Refused::Busy),
            s => Ok(Child { cap: Cap { slot: s as u32 } }),
        }
    }
}

// ---- Discovery ------------------------------------------------------------

/// A window on something a bus server found, with no type for its instance.
pub struct Window<C> { cap: Cap, va: usize, _c: PhantomData<C> }
impl<C: Class> Window<C> {
    pub fn open<R>(&self, f: impl for<'id> FnOnce(C::Regs<'id, Found<'id>>) -> R) -> R {
        let _ = &self.cap;
        f(C::view(Mint { base: Found { va: self.va, _id: PhantomData }, _l: PhantomData }))
    }
}

// ---- Threads --------------------------------------------------------------

/// Runs `f` on another thread of this domain, and waits for it. Scoped by a
/// closure, not a guard, because a guard could be forgotten.
pub fn scoped<F: FnOnce() + Send>(f: F) { f() }

// ---- Start of day ---------------------------------------------------------

/// For generated code only: how a domain's start-up grants become values.
pub mod genesis {
    use super::*;
    /// # Safety
    /// `slot` must be the kernel's slot of this kind for this image.
    pub unsafe fn port<I>(slot: u32) -> SupplyPort<I> { SupplyPort { cap: Cap { slot }, _i: PhantomData } }
    /// # Safety
    /// As `port`, and `va` must be where this Memory is mapped.
    pub unsafe fn buffer(slot: u32, va: usize, words: usize) -> Buffer<Cached> {
        Buffer { cap: Cap { slot }, va, words, _c: PhantomData }
    }
    /// # Safety
    /// As `port`.
    pub unsafe fn endpoint<P>(slot: u32) -> Endpoint<P> { Endpoint { cap: Cap { slot }, _p: PhantomData } }
    /// # Safety
    /// As `port`.
    pub unsafe fn server<P>(slot: u32) -> Server<P> { Server { cap: Cap { slot }, _p: PhantomData } }
    /// # Safety
    /// As `port`.
    pub unsafe fn trap(slot: u32) -> Trap { Trap { cap: Cap { slot } } }
    /// # Safety
    /// As `buffer`.
    pub unsafe fn ring<T>(va: usize, cap: u32) -> Ring<T> {
        assert!(cap != 0);
        Ring { va, cap, head: 0, tail: 0, _t: PhantomData }
    }
    /// # Safety
    /// As `buffer`, and `va` must be 8-byte aligned.
    pub unsafe fn read_map(slot: u32, va: usize, words: usize) -> ReadMap { ReadMap { _cap: Cap { slot }, va, words } }
    /// # Safety
    /// As `buffer`.
    pub unsafe fn window<C>(slot: u32, va: usize) -> Window<C> { Window { cap: Cap { slot }, va, _c: PhantomData } }
    /// # Safety
    /// `instance` must be the kernel's own statement.
    pub unsafe fn received(slot: u32, instance: u32) -> Received { Received { cap: Cap { slot }, kind: KIND_STREAM, tag: instance as u64 } }
    /// # Safety
    /// `scale` is the kernel's, from the start record.
    pub unsafe fn clock(scale: u64) -> Clock { Clock { scale } }
    /// # Safety
    /// Only a class's generated lifecycle may call this, from a hardware
    /// state that really means the Master has stopped reading `loan`.
    pub unsafe fn quiet<'a, I>(loan: &'a Loan<I>) -> Quiet<'a, I> { let _ = loan; Quiet(PhantomData) }
    /// # Safety
    /// As `quiet`, for `a`'s memory.
    pub unsafe fn quiet_attached<'a, I>(a: &'a Attached<I>) -> Quiet<'a, I> { let _ = a; Quiet(PhantomData) }
    /// # Safety
    /// As `port`, and the image must have been granted `R`.
    pub unsafe fn child(slot: u32) -> Child { Child { cap: Cap { slot } } }
    /// # Safety
    /// As `port`.
    pub unsafe fn own<R>(slot: u32) -> Own<R> { Own { cap: Cap { slot }, _r: PhantomData } }
    /// # Safety
    /// As `port`.
    pub unsafe fn memory<C>(slot: u32, words: usize) -> Memory<Full, C> {
        Memory { cap: Cap { slot }, words, _r: PhantomData }
    }
}
