use handoff::*;

const P: u64 = PAGE;
fn map() -> Box<Regions> {
    let mut m = Box::new(Regions::new());
    m.claim(0x4000_0000, 0x1000_0000, Kind::Free).unwrap();
    m.claim(0x4800_0000, 4 * P, Kind::Kernel).unwrap();
    m.claim(0x4900_0000, 8 * P, Kind::Bundle).unwrap();
    m.claim(0x4a00_0000, P, Kind::Handoff).unwrap();
    m.claim(0x4b00_0000, 16 * P, Kind::Stack).unwrap();
    m.claim(0x4c00_0000, 2 * P, Kind::Tables).unwrap();
    m
}
fn facts() -> Facts {
    Facts { seed: [7; 32], entropy: FROM_FIRMWARE, level: 2, at: 0x4a00_0000, rsdp: 0x4c00_0018, dtb: 0, bundle: 0x4900_0000, bundle_len: 8 * P - 100, stack_top: 0x4b00_0000 + 16 * P }
}
fn good() -> Vec<u8> { let mut b = vec![0u8; 16384]; write(&mut b, &facts(), &map()).unwrap().to_vec() }
fn set64(b: &mut [u8], at: usize, v: u64) { b[at..at + 8].copy_from_slice(&v.to_le_bytes()) }
fn set32(b: &mut [u8], at: usize, v: u32) { b[at..at + 4].copy_from_slice(&v.to_le_bytes()) }
fn broken(f: impl FnOnce(&mut Vec<u8>)) -> Result<(), Bad> { let mut b = good(); f(&mut b); Handoff::parse(&b).map(|_| ()) }
fn with(f: impl FnOnce(&mut Facts)) -> Result<(), Bad> { let mut x = facts(); f(&mut x); let mut b = vec![0u8; 16384]; write(&mut b, &x, &map()).map(|_| ()) }
/// The offset of the first region of a kind.
fn row(k: Kind) -> usize {
    let b = good();
    let h = Handoff::parse(&b).unwrap();
    HEADER + h.regions().position(|r| r.kind == k).unwrap() * REGION_BYTES
}

#[test]
fn a_good_handoff_reads_back() {
    let b = good();
    assert_eq!(length_of(&b), Ok(b.len()));
    let h = Handoff::parse(&b).unwrap();
    assert_eq!((h.seed, h.level, h.rsdp, h.dtb), ([7; 32], 2, 0x4c00_0018, 0));
    assert!(h.strong());
    assert_eq!(h.regions().map(|r| r.len).sum::<u64>(), 0x1000_0000, "claiming moved nothing in or out");
    assert_eq!(h.free_bytes(), 0x1000_0000 - 31 * P);
    let mut end = 0;
    for r in h.regions() { assert!(r.base >= end); end = r.end(); }
}

#[test]
fn a_counter_is_a_seed_and_isnt_strong() {
    let mut x = facts();
    x.entropy = FROM_COUNTER;
    let mut b = vec![0u8; 16384];
    let out = write(&mut b, &x, &map()).unwrap();
    assert!(!Handoff::parse(out).unwrap().strong());
    x.entropy = FROM_COUNTER | FROM_CPU;
    let mut b = vec![0u8; 16384];
    assert!(Handoff::parse(write(&mut b, &x, &map()).unwrap()).unwrap().strong());
}

#[test]
fn every_rule_can_fail() {
    assert_eq!(Handoff::parse(&[]).err(), Some(Bad::Short));
    assert_eq!(length_of(&[0; 8]), Err(Bad::Short));
    assert_eq!(length_of(&[0; 16]), Err(Bad::Magic));
    let mut b = good(); set64(&mut b, 8, u64::MAX);
    assert_eq!(length_of(&b), Err(Bad::Length), "the kernel mustn't map what this says");
    assert_eq!(broken(|b| b[1] = 0), Err(Bad::Magic));
    assert_eq!(broken(|b| set32(b, 4, 2)), Err(Bad::Version));
    assert_eq!(broken(|b| set64(b, 8, 1)), Err(Bad::Length));
    assert_eq!(broken(|b| b[127] = 1), Err(Bad::Reserved));
    assert_eq!(broken(|b| set32(b, 104, 513)), Err(Bad::TooMany));
    assert_eq!(broken(|b| set32(b, 104, 1)), Err(Bad::Length));
    assert_eq!(with(|f| f.level = 0), Err(Bad::Level));
    assert_eq!(with(|f| f.level = 3), Err(Bad::Level), "EL3 is the firmware's");
    assert_eq!(with(|f| f.seed = [0; 32]), Err(Bad::Seed));
    assert_eq!(with(|f| f.entropy = 0), Err(Bad::Seed));
    assert_eq!(with(|f| f.entropy = 8), Err(Bad::Seed));
    let k = row(Kind::Kernel);
    assert_eq!(broken(|b| b[k + 23] = 1), Err(Bad::Reserved));
    assert_eq!(broken(|b| set64(b, k + 8, 0)), Err(Bad::Empty));
    assert_eq!(broken(|b| set64(b, k, 0x4800_0001)), Err(Bad::Unaligned));
    assert_eq!(broken(|b| set64(b, k + 8, 100)), Err(Bad::Unaligned));
    assert_eq!(broken(|b| set64(b, k + 8, u64::MAX - 4095)), Err(Bad::OutOfRange), "wraps");
    assert_eq!(broken(|b| set32(b, k + 16, 99)), Err(Bad::UnknownKind));
    assert_eq!(broken(|b| set32(b, k + 16, 0)), Err(Bad::UnknownKind));
    assert_eq!(broken(|b| set64(b, k, 0x4000_0000)), Err(Bad::Overlap));
    assert_eq!(broken(|b| set32(b, k + 16, Kind::Free as u32)), Err(Bad::NotMerged));
    assert_eq!(broken(|b| set32(b, row(Kind::Stack) + 16, Kind::Reserved as u32)), Err(Bad::Count), "no stack");
    assert_eq!(broken(|b| set32(b, row(Kind::Bundle) + 16, Kind::Reserved as u32)), Err(Bad::Count), "no bundle");
    assert_eq!(broken(|b| set32(b, row(Kind::Handoff) + 16, Kind::Reserved as u32)), Err(Bad::Count), "no handoff");
    assert_eq!(broken(|b| set32(b, k + 16, Kind::Reserved as u32)), Err(Bad::Count), "no kernel");
    assert_eq!(with(|f| f.at = 0x4000_0000), Err(Bad::Misplaced), "not where it says it is");
    assert_eq!(with(|f| f.at = 0x4a00_0000 + P - 8), Err(Bad::Misplaced), "runs off its region");
    assert_eq!(with(|f| f.bundle = 0x4000_0000), Err(Bad::Misplaced));
    assert_eq!(with(|f| f.bundle_len = 0), Err(Bad::Misplaced));
    assert_eq!(with(|f| f.bundle_len = 9 * P), Err(Bad::Misplaced), "longer than its region");
    assert_eq!(with(|f| f.bundle_len = u64::MAX), Err(Bad::OutOfRange), "wraps");
    assert_eq!(with(|f| f.stack_top = 0), Err(Bad::Misplaced));
    assert_eq!(with(|f| f.stack_top = 0x4000_1000), Err(Bad::Misplaced), "not a stack");
    assert_eq!(with(|f| f.stack_top -= P), Err(Bad::Misplaced), "not the top of it");
    assert_eq!(with(|f| f.rsdp = 0x4000_0000), Err(Bad::Misplaced), "in memory the kernel will reuse");
    assert_eq!(with(|f| f.dtb = 0x4000_0000), Err(Bad::Misplaced));
}

#[test]
fn claims_lay_over_what_is_there() {
    let mut m = Box::new(Regions::new());
    m.claim(0, 10 * P, Kind::Free).unwrap();
    m.claim(2 * P, 2 * P, Kind::Reserved).unwrap();
    assert_eq!(m.as_slice(), [
        Region { base: 0, len: 2 * P, kind: Kind::Free },
        Region { base: 2 * P, len: 2 * P, kind: Kind::Reserved },
        Region { base: 4 * P, len: 6 * P, kind: Kind::Free },
    ], "a hole in the middle");
    m.claim(2 * P, 2 * P, Kind::Free).unwrap();
    assert_eq!(m.as_slice(), [Region { base: 0, len: 10 * P, kind: Kind::Free }], "and merged back");
    m.claim(20 * P, P, Kind::Runtime).unwrap();
    m.claim(5 * P, 20 * P, Kind::Kernel).unwrap();
    assert_eq!(m.as_slice(), [Region { base: 0, len: 5 * P, kind: Kind::Free }, Region { base: 5 * P, len: 20 * P, kind: Kind::Kernel }], "swallowing one whole");
    assert_eq!(m.claim(1, P, Kind::Free), Err(Bad::Unaligned));
    assert_eq!(m.claim(0, 0, Kind::Free), Err(Bad::Empty));
    assert_eq!(m.claim(u64::MAX - 4095, 2 * P, Kind::Free), Err(Bad::OutOfRange));
}

#[test]
fn a_full_map_says_so() {
    let mut m = Box::new(Regions::new());
    for i in 0..MAX_REGIONS as u64 { m.claim(i * 2 * P, P, Kind::Free).unwrap() }
    assert_eq!(m.claim(1 << 40, P, Kind::Free), Err(Bad::TooMany));
    assert_eq!(m.as_slice().len(), MAX_REGIONS);
}

/// Against a plain array of one kind per page, with claims in any order.
#[test]
fn claims_agree_with_a_page_by_page_model() {
    const PAGES: usize = 256;
    let kinds = [Kind::Free, Kind::Kernel, Kind::Reserved, Kind::Tables, Kind::Runtime];
    let mut x = 0x9e37_79b9_7f4a_7c15u64;
    let mut rnd = move |n: u64| { x ^= x << 13; x ^= x >> 7; x ^= x << 17; x % n };
    for _ in 0..3000 {
        let mut m = Box::new(Regions::new());
        let mut model = [None; PAGES];
        for _ in 0..1 + rnd(40) {
            let a = rnd(PAGES as u64);
            let n = 1 + rnd((PAGES as u64 - a).min(30));
            let k = kinds[rnd(5) as usize];
            m.claim(a * P, n * P, k).unwrap();
            for p in a..a + n { model[p as usize] = Some(k) }
            let mut flat = [None; PAGES];
            for r in m.as_slice() { for p in r.base / P..r.end() / P { flat[p as usize] = Some(r.kind) } }
            assert_eq!(flat, model);
            for w in m.as_slice().windows(2) {
                assert!(w[0].end() <= w[1].base, "sorted, with no overlap");
                assert!(w[0].end() < w[1].base || w[0].kind != w[1].kind, "merged");
            }
        }
    }
}

#[test]
fn hostile_bytes_are_refused_or_sound() {
    let base = good();
    let mut x = 0x2545_f491_4f6c_dd1du64;
    let mut rnd = move |n: u64| { x ^= x << 13; x ^= x >> 7; x ^= x << 17; x % n };
    let edge = [0u64, 1, 4095, 4096, u32::MAX as u64, u64::MAX, u64::MAX - 4095, 1 << 63, 0x4a00_0000, 0x4b00_0000];
    let (mut ok, mut refused) = (0, 0);
    for _ in 0..500_000 {
        let mut b = base.clone();
        for _ in 0..1 + rnd(3) {
            let at = rnd(b.len() as u64 - 8) as usize & !7;
            match rnd(3) {
                0 => set64(&mut b, at, edge[rnd(edge.len() as u64) as usize]),
                1 => b[at + rnd(8) as usize] ^= 1 << rnd(8),
                _ => { let v = u64::from_le_bytes(b[at..at + 8].try_into().unwrap()); set64(&mut b, at, v.wrapping_add(rnd(3) * 4096).wrapping_sub(4096)) }
            }
        }
        if rnd(16) == 0 { b.truncate(rnd(b.len() as u64) as usize) }
        match Handoff::parse(&b) {
            Err(_) => refused += 1,
            Ok(h) => {
                ok += 1;
                let mut end = 0;
                for r in h.regions() { assert!(r.base >= end && r.base % PAGE == 0 && r.len % PAGE == 0); end = r.end() }
                assert_eq!(h.regions().filter(|r| r.kind == Kind::Handoff).count(), 1);
                let stack = h.regions().find(|r| r.kind == Kind::Stack).unwrap();
                assert_eq!(stack.end(), h.stack_top);
            }
        }
    }
    assert!(ok > 1000 && refused > 100_000, "{ok} accepted, {refused} refused");
}
