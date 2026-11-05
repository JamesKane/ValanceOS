//! The probe model in Rust. The driver side lives in another crate that
//! has `#![forbid(unsafe_code)]`, so this file is the only trusted one.
#![no_std]
use core::cell::Cell;
use core::marker::PhantomData;
use core::ptr::{read_volatile, write_volatile};

const GPU_RCSU: usize = 0x1500_0000;
const GPU_REGS: usize = 0x1501_0000;
const MBOX_PM_TX: usize = 0x0659_0000;
const fn dpu_base(n: usize) -> usize { 0x1401_0000 + n * 0x7_0000 }

// Registers: the access is in the type, so a forbidden access has no method.
pub struct Ro; pub struct Rw;
pub trait Readable {} pub trait Writable {}
impl Readable for Ro {} impl Readable for Rw {} impl Writable for Rw {}
pub struct Reg<const ADDR: usize, A>(PhantomData<A>);
impl<const ADDR: usize, A: Readable> Reg<ADDR, A> {
    pub fn read(&self) -> u32 { unsafe { read_volatile(ADDR as *const u32) } }
}
impl<const ADDR: usize, A: Writable> Reg<ADDR, A> {
    pub fn write(&self, v: u32) { unsafe { write_volatile(ADDR as *mut u32, v) } }
}

pub struct Rcsu { _p: () }
impl Rcsu {
    pub fn pgctrl(&self) -> Reg<{ GPU_RCSU + 0x218 }, Rw> { Reg(PhantomData) }
    pub fn fuses(&self) -> Reg<{ GPU_RCSU + 0x304 }, Ro> { Reg(PhantomData) }
}

// The mailbox FIFO is 32 deep, so a watermark above 32 is meaningless.
pub struct Mailbox { _p: () }
impl Mailbox {
    pub fn set_watermark<const WORDS: u32>(&self) {
        // The block's value must be used: a discarded one vanishes at -O
        // across crates (see the README).
        let words = const { assert!(WORDS <= 32, "FIFO_WM above the FIFO's depth"); WORDS };
        unsafe { write_volatile((MBOX_PM_TX + 0xB8) as *mut u32, words) }
    }
}

// The GPU's bring-up order, as typestate.
pub struct Off; pub struct DomainOn; pub struct Clocked;
pub struct InReset; pub struct Released; pub struct Ready;
pub struct Gpu<S> { _s: PhantomData<S> }
fn gpu<S>() -> Gpu<S> { Gpu { _s: PhantomData } }
impl Gpu<Off> { pub fn domain_on(self) -> Gpu<DomainOn> { gpu() } }
impl Gpu<DomainOn> { pub fn clocks_on(self) -> Gpu<Clocked> { gpu() } }
impl Gpu<Clocked> { pub fn assert_reset(self) -> Gpu<InReset> { gpu() } }
impl Gpu<InReset> { pub fn release_reset(self) -> Gpu<Released> { gpu() } }
impl Gpu<Released> {
    pub fn enable_qchannel(self, r: &Rcsu) -> Gpu<Ready> {
        r.pgctrl().write(r.pgctrl().read() | 1);
        gpu()
    }
}
impl Gpu<Ready> {
    pub fn id(&self) -> u32 { unsafe { read_volatile(GPU_REGS as *const u32) } }
}

// A display engine: instance identity is in the type.
pub struct Dpu<const N: usize> { _p: () }
pub struct Lease<'d, const N: usize> { _d: PhantomData<&'d mut Dpu<N>> }
pub struct Regs<'l, const N: usize> { _l: PhantomData<&'l Lease<'l, N>> }
impl<const N: usize> Dpu<N> {
    pub fn power(&mut self) -> Lease<'_, N> { Lease { _d: PhantomData } }
    pub fn bind(&mut self, _s: Stream<N>) {}
}
impl<'d, const N: usize> Lease<'d, N> {
    pub fn regs(&self) -> Regs<'_, N> { Regs { _l: PhantomData } }
    pub fn scanout(&self, b: Buffer<Clean>) -> Loan<N> { Loan { b } }
}
impl<'l, const N: usize> Regs<'l, N> {
    pub fn status(&self) -> u32 { unsafe { read_volatile(dpu_base(N) as *const u32) } }
}

// A stream id: the authority to master memory. Not Copy, not Clone.
pub struct Stream<const N: usize> { _p: () }

// Coherence state of a buffer.
pub struct Cached; pub struct Clean;
pub struct Buffer<C> { addr: usize, _c: PhantomData<C> }
impl Buffer<Cached> {
    pub fn clean(self) -> Buffer<Clean> { Buffer { addr: self.addr, _c: PhantomData } }
}
impl<C> Buffer<C> {
    pub fn fill(&mut self, v: u32) { unsafe { write_volatile(self.addr as *mut u32, v) } }
}

// A buffer lent to a device. It must be retired: the device still has it.
pub struct Loan<const N: usize> { b: Buffer<Clean> }
impl<const N: usize> Loan<N> {
    pub fn retire(self) -> Buffer<Clean> {
        let b = Buffer { addr: self.b.addr, _c: PhantomData };
        core::mem::forget(self);
        b
    }
}
impl<const N: usize> Drop for Loan<N> {
    fn drop(&mut self) { const { panic!("a Loan was dropped, not retired") } }
}

// Execution contexts.
pub struct ThreadCtx { _p: () }
pub struct IrqCtx { _p: () }
pub fn sleep(_c: &ThreadCtx) {}

// What may cross a domain boundary: scalars and structs of scalars.
/// # Safety
/// The type holds no address that means anything in another domain.
pub unsafe trait Wire: Copy {}
unsafe impl Wire for u32 {} unsafe impl Wire for u64 {}
pub fn send<M: Wire>(_m: M) {}
#[macro_export]
macro_rules! wire {
    (struct $n:ident { $($f:ident : $t:ty),* $(,)? }) => {
        #[derive(Clone, Copy)] pub struct $n { $(pub $f: $t),* }
        const _: () = { const fn is_wire<T: $crate::WireField>() {} $(is_wire::<$t>();)* };
        $crate::__impl_wire!($n);
    };
}
pub trait WireField {}
impl WireField for u32 {} impl WireField for u64 {}
#[macro_export]
#[doc(hidden)]
macro_rules! __impl_wire { ($n:ident) => { impl $crate::Sealed for $n {} } }
pub trait Sealed {}
pub fn send_struct<M: Sealed + Copy>(_m: M) {}

// The machine description, checked while compiling.
#[derive(Clone, Copy)]
pub struct Win { pub base: u64, pub size: u64 }
pub const fn check_machine(w: &[Win]) {
    let mut i = 0;
    while i < w.len() {
        let mut j = i + 1;
        while j < w.len() {
            if w[i].base < w[j].base + w[j].size && w[j].base < w[i].base + w[i].size {
                panic!("two windows overlap");
            }
            j += 1;
        }
        i += 1;
    }
}

// Something only one core may touch.
pub struct Counter { n: Cell<u32> }
impl Counter {
    pub fn new() -> Self { Counter { n: Cell::new(0) } }
    pub fn bump(&self) { self.n.set(self.n.get() + 1) }
}
pub struct Core { _p: () }
pub fn run_on<F: FnOnce() + Send>(_c: Core, f: F) { f() }

// A device found at run time: its instance is a brand, not a type.
pub struct Nvme<'id> { base: usize, _id: PhantomData<fn(&'id ()) -> &'id ()> }
pub struct Queue<'id> { n: u32, _id: PhantomData<fn(&'id ()) -> &'id ()> }
pub fn discover<R>(base: usize, f: impl for<'id> FnOnce(Nvme<'id>, Queue<'id>) -> R) -> R {
    f(Nvme { base, _id: PhantomData }, Queue { n: 0, _id: PhantomData })
}
impl<'id> Nvme<'id> {
    pub fn ring(&self, q: &Queue<'id>) {
        unsafe { write_volatile((self.base + 0x1000) as *mut u32, q.n) }
    }
}

// What a domain is given at start. There is no other way to get these.
pub struct Grants {
    pub gpu: Gpu<Off>, pub rcsu: Rcsu, pub mbox: Mailbox,
    pub dpu3: Dpu<3>, pub dpu4: Dpu<4>, pub stream3: Stream<3>, pub stream4: Stream<4>,
    pub buf: Buffer<Cached>, pub thread: ThreadCtx, pub irq: IrqCtx, pub core1: Core,
}
