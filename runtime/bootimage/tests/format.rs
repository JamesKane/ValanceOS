//! Each rule, broken on its own, and then bytes from nobody in particular.
use bootimage::{*, write::{Part, bundle, image}};

const TEXT: &[u8] = &[0xaa; 100];
fn good() -> Vec<u8> {
    image(0x10010, 0x4000, &[
        Part { va: 0x10000, mem_len: 0x1000, flags: READ | EXEC, data: TEXT },
        Part { va: 0x20000, mem_len: 0x3000, flags: READ | WRITE, data: &[1, 2, 3] },
    ]).unwrap()
}
/// Field offsets in the first segment.
const S0: usize = IMAGE_HEADER;
const S1: usize = IMAGE_HEADER + SEGMENT_BYTES;
fn set64(b: &mut [u8], at: usize, v: u64) { b[at..at + 8].copy_from_slice(&v.to_le_bytes()) }
fn set32(b: &mut [u8], at: usize, v: u32) { b[at..at + 4].copy_from_slice(&v.to_le_bytes()) }
fn broken(f: impl FnOnce(&mut Vec<u8>)) -> Result<(), Bad> { let mut b = good(); f(&mut b); Image::parse(&b).map(|_| ()) }

#[test]
fn sha256_agrees_with_the_standard() {
    let hex = |d: [u8; 32]| d.iter().map(|b| format!("{b:02x}")).collect::<String>();
    assert_eq!(hex(sha256(b"")), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    assert_eq!(hex(sha256(b"abc")), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    assert_eq!(hex(sha256(b"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")), "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    assert_eq!(hex(sha256(&vec![b'a'; 1_000_000])), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

/// Padding changes at 55, 56, 63 and 64 bytes. Each of these is a different path.
#[test]
fn sha256_at_the_padding_edges() {
    let hex = |d: [u8; 32]| d.iter().map(|b| format!("{b:02x}")).collect::<String>();
    for (n, want) in [
        (55, "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318"),
        (56, "b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a"),
        (63, "7d3e74a05d7db15bce4ad9ec0658ea98e3f06eeecf16b4c6fff2da457ddc2f34"),
        (64, "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb"),
    ] { assert_eq!(hex(sha256(&vec![b'a'; n])), want, "{n} bytes") }
}

#[test]
fn a_good_image_reads_back() {
    let b = good();
    let i = Image::parse(&b).unwrap();
    assert_eq!((i.entry, i.stack), (0x10010, 0x4000));
    let s: Vec<_> = i.segments().collect();
    assert_eq!(s.len(), 2);
    assert_eq!(i.payload(&s[0]), TEXT);
    assert_eq!(i.payload(&s[1]), [1, 2, 3]);
    assert_eq!((s[1].va, s[1].mem_len, s[1].flags), (0x20000, 0x3000, READ | WRITE));
    assert_eq!(b.len() % PAGE as usize, 0);
}

#[test]
fn every_rule_of_an_image_can_fail() {
    assert_eq!(Image::parse(&[]).err(), Some(Bad::Short));
    assert_eq!(broken(|b| b.truncate(40)), Err(Bad::Short));
    assert_eq!(broken(|b| b[0] = b'X'), Err(Bad::Magic));
    assert_eq!(broken(|b| set32(b, 4, 2)), Err(Bad::Version));
    assert_eq!(broken(|b| set64(b, 8, 1)), Err(Bad::Length));
    assert_eq!(broken(|b| { b.truncate(4096); set64(b, 8, 4096) }), Err(Bad::OutOfRange));
    assert_eq!(broken(|b| { let n = b.len() as u64 + 4096; b.resize(n as usize, 0); set64(b, 8, n) }), Err(Bad::Length), "bytes after the end");
    assert_eq!(broken(|b| b[40] = 1), Err(Bad::Reserved));
    assert_eq!(broken(|b| b[S0 + 36] = 1), Err(Bad::Reserved));
    assert_eq!(broken(|b| b[S1 + 39] = 1), Err(Bad::Reserved));
    assert_eq!(broken(|b| set32(b, 32, 0)), Err(Bad::Empty));
    assert_eq!(broken(|b| set32(b, 32, 17)), Err(Bad::TooMany));
    assert_eq!(broken(|b| set32(b, 32, u32::MAX)), Err(Bad::TooMany));
    assert_eq!(broken(|b| set64(b, 24, 0)), Err(Bad::Stack));
    assert_eq!(broken(|b| set64(b, 24, 100)), Err(Bad::Stack));
    assert_eq!(broken(|b| set64(b, 24, MAX_STACK + PAGE)), Err(Bad::Stack));
    assert_eq!(broken(|b| set64(b, S0 + 8, 0)), Err(Bad::Empty));
    assert_eq!(broken(|b| set64(b, S0, 0x10001)), Err(Bad::Unaligned));
    assert_eq!(broken(|b| set64(b, S0 + 16, 0x1001)), Err(Bad::Unaligned));
    assert_eq!(broken(|b| set64(b, S0, 0)), Err(Bad::NotUser), "page 0 stays unmapped");
    assert_eq!(broken(|b| set64(b, S1, USER_TOP - PAGE)), Err(Bad::NotUser), "runs into the windows");
    assert_eq!(broken(|b| set64(b, S1 + 8, u64::MAX)), Err(Bad::OutOfRange), "wraps");
    assert_eq!(broken(|b| set64(b, S0 + 24, 0x1001)), Err(Bad::TooLong));
    assert_eq!(broken(|b| { set64(b, S1 + 8, 1 << 20); set64(b, S1 + 24, 1 << 20) }), Err(Bad::OutOfRange));
    assert_eq!(broken(|b| { set64(b, S1 + 16, u64::MAX - 4095); }), Err(Bad::OutOfRange), "wraps");
    assert_eq!(broken(|b| set32(b, S0 + 32, READ | WRITE | EXEC)), Err(Bad::Flags), "W^X");
    assert_eq!(broken(|b| set32(b, S1 + 32, WRITE)), Err(Bad::Flags));
    assert_eq!(broken(|b| set32(b, S0 + 32, READ | EXEC | 8)), Err(Bad::Flags));
    assert_eq!(broken(|b| set32(b, S0 + 32, 0)), Err(Bad::Flags));
    assert_eq!(broken(|b| set64(b, S1, 0x10000)), Err(Bad::Overlap), "two on one page");
    assert_eq!(broken(|b| set64(b, S1, 0x8000)), Err(Bad::Overlap), "out of order");
    assert_eq!(broken(|b| set64(b, S1 + 16, 0x1000)), Err(Bad::Overlap), "one set of bytes twice");
    assert_eq!(broken(|b| set64(b, 16, 0x20000)), Err(Bad::Entry), "data isn't code");
    assert_eq!(broken(|b| set64(b, 16, 0x10000 + 100)), Err(Bad::Entry), "past the code that was written");
    assert_eq!(broken(|b| set64(b, 16, 0)), Err(Bad::Entry));
}

#[test]
fn page_rounding_is_counted() {
    // A segment that ends mid-page owns the rest of the page.
    let r = image(0x10000, 0x1000, &[
        Part { va: 0x10000, mem_len: 0x800, flags: READ | EXEC, data: &[0; 8] },
        Part { va: 0x11000, mem_len: 0x800, flags: READ | WRITE, data: &[] },
    ]);
    assert!(r.is_ok());
    let mut b = r.unwrap();
    set64(&mut b, S0 + 8, 0x1800);
    assert_eq!(Image::parse(&b).err(), Some(Bad::Overlap));
}

fn good_bundle() -> Vec<u8> { let i = good(); bundle("sky1", &[("drv_dpu", &i), ("srv_power", &i), ("drv_vpu", &i)]).unwrap() }
/// Re-signs what's been changed, so a rule behind the digest is what's tested.
fn rebroken(f: impl FnOnce(&mut Vec<u8>)) -> Result<(), Bad> {
    let mut b = good_bundle();
    f(&mut b);
    let d = sha256(&b[40..]);
    b[8..40].copy_from_slice(&d);
    Bundle::parse(&b).map(|_| ())
}
const E0: usize = BUNDLE_HEADER;
const E1: usize = BUNDLE_HEADER + ENTRY_BYTES;

#[test]
fn a_good_bundle_reads_back_and_order_changes_nothing() {
    let i = good();
    let a = bundle("sky1", &[("drv_dpu", &i), ("srv_power", &i)]).unwrap();
    let b = bundle("sky1", &[("srv_power", &i), ("drv_dpu", &i)]).unwrap();
    assert_eq!(a, b, "reproducible");
    let x = Bundle::parse(&a).unwrap();
    assert_eq!(x.chip(), "sky1");
    assert_eq!(x.names().collect::<Vec<_>>(), ["drv_dpu", "srv_power"]);
    assert_eq!(x.find("srv_power").unwrap().entry, 0x10010);
    assert!(x.find("nothing").is_none());
    assert_eq!(x.for_chip("sky1"), Ok(()));
    assert_eq!(x.for_chip("k3"), Err(Bad::Chip));
}

#[test]
fn every_rule_of_a_bundle_can_fail() {
    assert_eq!(Bundle::parse(&[0; 10]).err(), Some(Bad::Short));
    assert_eq!(rebroken(|b| b[0] = 0), Err(Bad::Magic));
    assert_eq!(rebroken(|b| set32(b, 4, 9)), Err(Bad::Version));
    assert_eq!(rebroken(|b| set64(b, 40, 1)), Err(Bad::Length));
    assert_eq!(rebroken(|b| b[53] = 1), Err(Bad::Reserved));
    assert_eq!(rebroken(|b| b[79] = 1), Err(Bad::Reserved));
    assert_eq!(rebroken(|b| set32(b, 48, 0)), Err(Bad::Empty));
    assert_eq!(rebroken(|b| set32(b, 48, 65)), Err(Bad::TooMany));
    assert_eq!(rebroken(|b| b[56] = 0), Err(Bad::Name), "no chip");
    assert_eq!(rebroken(|b| b[E0] = 0), Err(Bad::Name), "no name");
    assert_eq!(rebroken(|b| b[E0 + 2] = 0xff), Err(Bad::Name), "not text");
    assert_eq!(rebroken(|b| { b[E0 + 7] = 0; b[E0 + 8] = b'x' }), Err(Bad::Name), "a name with a hole");
    assert_eq!(rebroken(|b| b.copy_within(E0..E0 + 32, E1)), Err(Bad::Name), "the same name twice");
    assert_eq!(rebroken(|b| { let (x, y) = (b[E0..E0 + 32].to_vec(), b[E1..E1 + 32].to_vec()); b[E0..E0 + 32].copy_from_slice(&y); b[E1..E1 + 32].copy_from_slice(&x) }), Err(Bad::Name), "out of order");
    assert_eq!(rebroken(|b| { let v = u64::from_le_bytes(b[E0 + 32..E0 + 40].try_into().unwrap()); set64(b, E0 + 32, v + 1) }), Err(Bad::Unaligned));
    assert_eq!(rebroken(|b| { let v = u64::from_le_bytes(b[E1 + 32..E1 + 40].try_into().unwrap()); set64(b, E1 + 32, v - 4096) }), Err(Bad::Overlap), "one overlapping another");
    assert_eq!(rebroken(|b| set64(b, E0 + 40, u64::MAX)), Err(Bad::OutOfRange), "wraps");
    let at = BUNDLE_HEADER + 3 * ENTRY_BYTES;
    assert_eq!(rebroken(|b| { let n = at.next_multiple_of(4096); b[n] = b'X' }), Err(Bad::Magic), "the images are checked too");
    assert_eq!(rebroken(|b| { let n = b.len() + 4096; b.resize(n, 0); set64(b, 40, n as u64) }), Err(Bad::Length), "bytes after the end");
    assert_eq!(bundle("a-chip-name-that-is-too-long", &[]).err(), Some(Bad::Chip));
    assert_eq!(bundle("c", &[(&"n".repeat(33), &good())]).err(), Some(Bad::Name));
}

/// Any single flipped bit anywhere after the digest field is found.
#[test]
fn the_digest_finds_any_flipped_bit() {
    let good = good_bundle();
    let mut x = 0x9e37_79b9_7f4a_7c15u64;
    for _ in 0..3000 {
        x ^= x << 13; x ^= x >> 7; x ^= x << 17;
        let mut b = good.clone();
        let at = 8 + (x as usize >> 8) % (b.len() - 8);
        b[at] ^= 1 << (x & 7);
        // The length is looked at first, so a flip there is refused as that.
        let want = if (40..48).contains(&at) { Bad::Length } else { Bad::Digest };
        assert_eq!(Bundle::parse(&b).err(), Some(want), "byte {at}");
    }
}

/// Nothing a file says can make `parse` panic, and what's accepted is sound.
#[test]
fn hostile_bytes_are_refused_or_sound() {
    let base = good();
    let mut x = 0x2545_f491_4f6c_dd1du64;
    let mut rnd = move |n: u64| { x ^= x << 13; x ^= x >> 7; x ^= x << 17; x % n };
    let edge = [0u64, 1, 4095, 4096, 4097, USER_TOP, USER_TOP - 1, u32::MAX as u64, u64::MAX, u64::MAX - 4095, 1 << 63];
    let (mut ok, mut refused) = (0, 0);
    for _ in 0..1_000_000 {
        let mut b = base.clone();
        for _ in 0..1 + rnd(4) {
            // Fields, mostly: a change in the payload isn't interesting.
            let at = rnd((IMAGE_HEADER + 2 * SEGMENT_BYTES) as u64) as usize & !7;
            match rnd(3) {
                0 => set64(&mut b, at, edge[rnd(edge.len() as u64) as usize]),
                1 => b[at + rnd(8) as usize] ^= 1 << rnd(8),
                _ => { let v = u64::from_le_bytes(b[at..at + 8].try_into().unwrap()); set64(&mut b, at, v.wrapping_add(rnd(3) * 4096).wrapping_sub(4096)) }
            }
        }
        if rnd(16) == 0 { b.truncate(rnd(b.len() as u64) as usize) }
        match Image::parse(&b) {
            Err(_) => refused += 1,
            Ok(i) => {
                ok += 1;
                let mut end = PAGE;
                for s in i.segments() {
                    assert!(s.va >= end && s.va % PAGE == 0 && s.va + s.mem_len <= USER_TOP);
                    assert!(s.flags & WRITE == 0 || s.flags & EXEC == 0, "W^X");
                    assert_eq!(i.payload(&s).len() as u64, s.file_len);
                    end = (s.va + s.mem_len).next_multiple_of(PAGE);
                }
                assert!(i.segments().any(|s| s.flags & EXEC != 0 && i.entry >= s.va && i.entry < s.va + s.file_len));
            }
        }
    }
    assert!(ok > 1000 && refused > 100_000, "{ok} accepted, {refused} refused: this has to reach both");
}
