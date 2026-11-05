//! All of it against fake memory, with `walk` and the architecture's bit layout as
//! the second opinion. A wrong bit here is a hole in every domain.
use bootimage::{EXEC, Image, READ, WRITE, write::{Part, image}};
use qk_core::{PAGE, Phys, frames::Frames, load::{Bad, load}, mmu::*, sched::{self, Queue}, sys::{self, *}};
use std::collections::HashMap;

/// Memory as the kernel finds it: full of whatever was there. A page reads as zero
/// only once it's been zeroed, so nothing here can pass by luck.
const DIRTY: u8 = 0xa5;
#[derive(Default)]
struct Ram(HashMap<u64, Vec<u8>>);
impl Ram {
    fn page(&mut self, at: u64) -> &mut Vec<u8> { self.0.entry(at & !(PAGE - 1)).or_insert_with(|| vec![DIRTY; 4096]) }
}
impl Phys for Ram {
    fn read(&self, t: u64, i: usize) -> u64 {
        self.0.get(&t).map_or(u64::from_ne_bytes([DIRTY; 8]), |p| u64::from_le_bytes(p[i * 8..i * 8 + 8].try_into().unwrap()))
    }
    fn write(&mut self, t: u64, i: usize, v: u64) { self.page(t)[i * 8..i * 8 + 8].copy_from_slice(&v.to_le_bytes()) }
    fn zero(&mut self, p: u64) { self.0.insert(p, vec![0; 4096]); }
    fn put(&mut self, at: u64, b: &[u8]) { let o = (at % PAGE) as usize; self.page(at)[o..o + b.len()].copy_from_slice(b) }
    fn get(&self, at: u64, out: &mut [u8]) {
        let o = (at % PAGE) as usize;
        match self.0.get(&(at & !(PAGE - 1))) { Some(p) => out.copy_from_slice(&p[o..o + out.len()]), None => out.fill(DIRTY) }
    }
}
fn setup() -> (Ram, Frames, u64) {
    let (mut ram, mut f) = (Ram::default(), Frames::new());
    f.add(0x4000_0000, 0x1000_0000);
    let root = new_root(&mut ram, &mut f).unwrap();
    (ram, f, root)
}

#[test]
fn frames_are_given_once_and_never_page_0() {
    let mut f = Frames::new();
    f.add(0, 3 * PAGE);
    f.add(0x10_0800, 2 * PAGE); // ragged: one whole page in it
    assert_eq!(f.left(), 3);
    let got: Vec<u64> = std::iter::from_fn(|| f.take()).collect();
    assert_eq!(got, [PAGE, 2 * PAGE, 0x10_1000]);
    assert_eq!((f.left(), f.taken()), (0, 3));
    assert_eq!(f.take(), None);
    let mut g = Frames::new();
    g.add(0x1000, 0x800);
    assert_eq!(g.left(), 0, "less than a page");
}

/// The bits as the Arm ARM has them, written out again, not through the code.
#[test]
fn access_means_what_the_architecture_says() {
    let bit = |e: u64, n: u32| e >> n & 1;
    let ap = |e: u64| (e >> 6) & 3;
    for (a, want_ap, pxn, uxn) in [
        (Access::KernelRx, 0b10, 0, 1), (Access::KernelRo, 0b10, 1, 1), (Access::KernelRw, 0b00, 1, 1), (Access::Device, 0b00, 1, 1),
        (Access::UserRx, 0b11, 1, 0), (Access::UserRo, 0b11, 1, 1), (Access::UserRw, 0b01, 1, 1),
    ] {
        let e = entry(0x4000_1000, a);
        assert_eq!(e & 3, 3, "a valid page");
        assert_eq!(e & 0x0000_ffff_ffff_f000, 0x4000_1000);
        assert_eq!(ap(e), want_ap, "{a:?}");
        assert_eq!((bit(e, 53), bit(e, 54)), (pxn, uxn), "{a:?}");
        assert_eq!(bit(e, 10), 1, "the access flag, or the first touch faults");
        assert_eq!((e >> 2) & 7, (a == Access::Device) as u64, "memory attribute index");
        let writable = ap(e) & 2 == 0;
        assert!(!(writable && pxn == 0), "{a:?} is writable and runs at EL1");
        assert!(!(ap(e) == 0b01 && uxn == 0), "{a:?} is writable and runs at EL0");
        assert!(!(ap(e) & 1 == 1 && pxn == 0), "{a:?} is reachable by EL0 and runs at EL1");
    }
}

#[test]
fn a_mapping_can_be_walked_and_never_replaced() {
    let (mut r, mut f, root) = setup();
    map(root, 0x10_0000, 0x4100_0000, Access::UserRw, &mut r, &mut f).unwrap();
    assert_eq!(walk(root, 0x10_0000, &r), Some(entry(0x4100_0000, Access::UserRw)));
    assert_eq!(walk(root, 0x10_1000, &r), None);
    assert_eq!(walk(root, 1 << 48, &r), None);
    assert_eq!(map(root, 0x10_0000, 0x4200_0000, Access::UserRx, &mut r, &mut f), Err(No::Taken));
    assert_eq!(map(root, 0x10_0001, 0x4200_0000, Access::UserRx, &mut r, &mut f), Err(No::Unaligned));
    assert_eq!(map(root, 0x10_2000, 0x4200_0001, Access::UserRx, &mut r, &mut f), Err(No::Unaligned));
    assert_eq!(map(root, 1 << 48, 0x4200_0000, Access::UserRx, &mut r, &mut f), Err(No::OutOfRange));
    assert_eq!(map(root, 0x10_2000, 1 << 48, Access::UserRx, &mut r, &mut f), Err(No::OutOfRange));
}

#[test]
fn running_out_of_memory_is_an_answer() {
    let (mut r, mut f) = (Ram::default(), Frames::new());
    f.add(0x4000_0000, 2 * PAGE);
    let root = new_root(&mut r, &mut f).unwrap();
    assert_eq!(map(root, 0x1000, 0x5000_0000, Access::UserRo, &mut r, &mut f), Err(No::Memory));
}

/// Walks every mapping in a large random set against a plain list.
#[test]
fn mappings_agree_with_a_plain_list() {
    let (mut r, mut f, root) = setup();
    let mut model = HashMap::new();
    let mut x = 0x9e37_79b9_7f4a_7c15u64;
    let mut rnd = move |n: u64| { x ^= x << 13; x ^= x >> 7; x ^= x << 17; x % n };
    for _ in 0..20_000 {
        // Clustered, so tables are shared, and scattered, so they aren't.
        let va = (rnd(4) << 39 | rnd(4) << 30 | rnd(8) << 21 | rnd(64) << 12) & 0xffff_ffff_f000;
        let pa = 0x5000_0000 + rnd(1 << 16) * PAGE;
        let a = [Access::UserRx, Access::UserRo, Access::UserRw][rnd(3) as usize];
        match map(root, va, pa, a, &mut r, &mut f) {
            Ok(()) => assert!(model.insert(va, entry(pa, a)).is_none()),
            Err(e) => { assert_eq!(e, No::Taken); assert!(model.contains_key(&va)) }
        }
    }
    assert!(model.len() > 1000);
    for (va, e) in &model { assert_eq!(walk(root, *va, &r), Some(*e)) }
    for _ in 0..20_000 {
        let va = (rnd(4) << 39 | rnd(4) << 30 | rnd(8) << 21 | rnd(64) << 12) & 0xffff_ffff_f000;
        assert_eq!(walk(root, va, &r), model.get(&va).copied());
    }
}

#[test]
fn a_clone_sees_the_kernel_and_keeps_its_own_mappings_to_itself() {
    let (mut r, mut f, kernel) = setup();
    map(kernel, 0x4800_0000, 0x4800_0000, Access::KernelRx, &mut r, &mut f).unwrap();
    map(kernel, 0x0900_0000, 0x0900_0000, Access::Device, &mut r, &mut f).unwrap();
    let a = clone_root(kernel, &mut r, &mut f).unwrap();
    let b = clone_root(kernel, &mut r, &mut f).unwrap();
    assert_eq!(walk(a, 0x4800_0000, &r), walk(kernel, 0x4800_0000, &r));
    assert_eq!(walk(b, 0x0900_0000, &r), walk(kernel, 0x0900_0000, &r));
    map(a, 0x10_0000, 0x5000_0000, Access::UserRw, &mut r, &mut f).unwrap();
    assert!(walk(a, 0x10_0000, &r).is_some());
    assert_eq!(walk(b, 0x10_0000, &r), None, "one domain's page isn't another's");
    assert_eq!(walk(kernel, 0x10_0000, &r), None, "or the kernel's");
}

#[test]
fn the_kernels_pages_are_mapped_and_not_a_programs_to_read() {
    let (mut r, mut f, root) = setup();
    map(root, 0x4800_0000, 0x4800_0000, Access::KernelRw, &mut r, &mut f).unwrap();
    map(root, 0x4800_1000, 0x4800_1000, Access::KernelRx, &mut r, &mut f).unwrap();
    map(root, 0x0900_0000, 0x0900_0000, Access::Device, &mut r, &mut f).unwrap();
    map(root, 0x10_0000, 0x5000_0000, Access::UserRo, &mut r, &mut f).unwrap();
    map(root, 0x10_1000, 0x5000_1000, Access::UserRo, &mut r, &mut f).unwrap();
    r.put(0x5000_0ffe, &[1, 2]);
    r.put(0x5000_1000, &[3, 4]);
    let mut b = [0; 4];
    assert!(copy_from_user(root, 0x10_0ffe, &mut b, &r), "across a page");
    assert_eq!(b, [1, 2, 3, 4]);
    let mut b = [0; 1];
    assert!(!copy_from_user(root, 0x4800_0000, &mut b, &r), "kernel data");
    assert!(!copy_from_user(root, 0x4800_1000, &mut b, &r), "kernel code");
    assert!(!copy_from_user(root, 0x0900_0000, &mut b, &r), "a device");
    assert!(!copy_from_user(root, 0, &mut b, &r), "null");
    assert!(!copy_from_user(root, 0x20_0000, &mut b, &r), "unmapped");
    assert!(!copy_from_user(root, u64::MAX, &mut b, &r), "wraps");
    let mut b = [0; 8193];
    assert!(!copy_from_user(root, 0x10_0000, &mut b, &r), "runs off the end");
    let mut b = [0; 2];
    assert!(!copy_from_user(root, u64::MAX - 1, &mut b, &r), "wraps part way");
    assert!(copy_from_user(root, 0x10_0000, &mut [], &r), "nothing is fine");
}

const FLOOR: u64 = 0x0800_0000;
fn program(data: &[u8]) -> Vec<u8> {
    image(0x10_0010, 0x4000, &[
        Part { va: 0x10_0000, mem_len: 0x2000, flags: READ | EXEC, data },
        Part { va: 0x20_0000, mem_len: 0x3000, flags: READ | WRITE, data: &[9; 5000] },
        Part { va: 0x30_0000, mem_len: 0x1000, flags: READ, data: &[7] },
    ]).unwrap()
}

#[test]
fn a_program_lands_where_it_says_as_it_says() {
    let (mut r, mut f, root) = setup();
    let b = program(&[0xaa; 5000]);
    let i = Image::parse(&b).unwrap();
    let s = load(&i, root, FLOOR, &mut r, &mut f).unwrap();
    assert_eq!((s.pc, s.sp), (0x10_0010, FLOOR));
    let access = |va| walk(root, va, &r).map(|e| e & !0x0000_ffff_ffff_f000);
    let bits = |a| entry(0, a);
    assert_eq!(access(0x10_0000), Some(bits(Access::UserRx)));
    assert_eq!(access(0x10_1000), Some(bits(Access::UserRx)));
    assert_eq!(access(0x20_2000), Some(bits(Access::UserRw)));
    assert_eq!(access(0x30_0000), Some(bits(Access::UserRo)));
    let mut got = vec![0; 5000];
    assert!(copy_from_user(root, 0x10_0000, &mut got, &r));
    assert_eq!(got, vec![0xaa; 5000], "across pages");
    let mut tail = [1u8; 3192];
    assert!(copy_from_user(root, 0x10_1388, &mut tail, &r));
    assert_eq!(tail, [0u8; 3192], "the rest of a segment is zero");
    let mut bss = [1u8; 8];
    assert!(copy_from_user(root, 0x20_2000, &mut bss, &r));
    assert_eq!(bss, [0; 8], "a page with nothing from the file");
    // The stack, and the hole under it.
    for va in [FLOOR - 0x1000, FLOOR - 0x4000] { assert_eq!(access(va), Some(bits(Access::UserRw))) }
    assert_eq!(access(FLOOR - 0x5000), None, "the guard page");
    assert_eq!(access(FLOOR), None, "nothing above the stack");
}

#[test]
fn a_program_cant_reach_the_kernels_tables_or_its_own_guard() {
    let (mut r, mut f, root) = setup();
    let high = |va: u64| image(va, 0x1000, &[Part { va, mem_len: 0x1000, flags: READ | EXEC, data: &[0; 8] }]).unwrap();
    let b = high(FLOOR);
    assert_eq!(load(&Image::parse(&b).unwrap(), root, FLOOR, &mut r, &mut f), Err(Bad::OverKernel));
    let b = high(FLOOR - 0x2000);
    assert_eq!(load(&Image::parse(&b).unwrap(), root, FLOOR, &mut r, &mut f), Err(Bad::OverKernel), "on the stack's guard page");
    let b = high(FLOOR - 0x3000);
    assert!(load(&Image::parse(&b).unwrap(), root, FLOOR, &mut r, &mut f).is_ok(), "just below it");
}

#[test]
fn calls_and_traps_decode() {
    assert_eq!(decode(SYS_DEBUG, 5, 6), Call::Debug { at: 5, len: 6 });
    assert_eq!(decode(SYS_EXIT, 3, 0), Call::Exit(3));
    assert_eq!(decode(0, 0, 0), Call::Unknown);
    assert_eq!(decode(u64::MAX, 0, 0), Call::Unknown);
    for (ec, t) in [(0x15, Trap::Call), (0x20, Trap::Instruction), (0x24, Trap::Data), (0x22, Trap::Pc), (0x26, Trap::Sp), (0, Trap::Illegal), (0x18, Trap::Illegal), (0x3f, Trap::Other(0x3f))] {
        assert_eq!(classify(ec << 26 | 0x1ff), t);
    }
}

// Every order of stops and ends, for every small queue: the whole space, not a sample.
// `limit` is how many were alive when each last left the CPU. All of those can go
// first, once, and no more: that's what no one being passed over means.
#[derive(Clone, Copy)]
struct Turns { waited: [usize; 4], limit: [usize; 4], ended: [bool; 4] }
impl Turns { fn alive(&self) -> usize { self.ended.iter().filter(|e| !**e).count() } }

fn turns(running: Option<usize>, q: &mut Queue<4>, mut t: Turns, depth: usize, seen: &mut u64) {
    *seen += 1;
    if depth == 0 { return }
    let Some(me) = running else {
        let Some(id) = q.next() else { return assert_eq!(t.alive(), 0, "someone was lost") };
        assert!(!t.ended[id], "{id} ran after it ended");
        assert!(t.waited[id] < t.limit[id], "{id} waited {} turns behind {}", t.waited[id], t.limit[id]);
        for i in 0..4 { t.waited[i] = if i == id { 0 } else { t.waited[i] + 1 } }
        return turns(Some(id), q, t, depth - 1, seen);
    };
    let held: Vec<usize> = core::iter::from_fn(|| q.next()).collect();
    for stop in [true, false] {
        let (mut copy, mut t) = (Queue::<4>::new(), t);
        for id in &held { assert!(copy.add(*id)) }
        if stop {
            t.limit[me] = t.alive();
            assert!(copy.add(me));
            assert!(!copy.add(me), "{me} queued twice");
        } else { t.ended[me] = true }
        turns(None, &mut copy, t, depth - 1, seen);
    }
}

#[test]
fn nobody_is_passed_over_or_comes_back() {
    let mut seen = 0;
    for n in 1..=4 {
        let mut q = Queue::<4>::new();
        for i in 0..n { assert!(q.add(i)) }
        let mut ended = [false; 4];
        for e in ended.iter_mut().skip(n) { *e = true }
        turns(None, &mut q, Turns { waited: [0; 4], limit: [n; 4], ended }, 64, &mut seen);
    }
    println!("{seen} states"); assert!(seen > 10_000, "only {seen} states: this walked nothing");
}

#[test]
fn a_queue_refuses_what_would_break_it() {
    let mut q = Queue::<2>::new();
    assert_eq!(q.next(), None);
    assert!(q.add(1) && !q.add(1) && q.add(2) && !q.add(3));
    assert_eq!(q.len(), 2);
    assert_eq!((q.next(), q.next(), q.next()), (Some(1), Some(2), None));
    assert!(q.is_empty());
    // Round the end of its array, more than once.
    for i in 0..9 { assert!(q.add(i)); assert_eq!(q.next(), Some(i)) }
}

#[test]
fn a_slice_is_a_hundredth_and_needs_a_counter() {
    assert_eq!(sched::slice(62_500_000), Some(625_000));
    assert_eq!(sched::slice(1_000_000_000), Some(10_000_000));
    assert_eq!(sched::slice(100), Some(1));
    assert_eq!(sched::slice(99), None);
    assert_eq!(sched::slice(0), None);
}

#[test]
fn interrupts_and_stop_decode() {
    assert_eq!(sys::interrupt(27), sys::Irq::Timer);
    for id in 1020..=1023 { assert_eq!(sys::interrupt(id), sys::Irq::Spurious) }
    assert_eq!(sys::interrupt(26), sys::Irq::Other(26));
    assert_eq!(sys::interrupt(1019), sys::Irq::Other(1019));
    assert_eq!(sys::decode(sys::SYS_STOP, 3, 0), sys::Call::Stop { leave: 3 });
}
