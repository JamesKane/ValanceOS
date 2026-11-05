//! A real aarch64 program, linked by the real linker, through the real tool, and
//! what comes out compared with what an independent reader says went in.
use bootimage::*;
use std::{env, fs, path::{Path, PathBuf}, process::Command};

const PROGRAM: &str = r#"
#![no_std]
#![no_main]
static TABLE: [u32; 4] = [0xdead_beef, 2, 3, 4];
static mut COUNTER: u32 = 7;
static mut SPACE: [u8; 20000] = [0; 20000];
#[unsafe(no_mangle)]
pub extern "C" fn _start() -> u32 {
    unsafe {
        let c = core::ptr::addr_of_mut!(COUNTER);
        c.write_volatile(c.read_volatile() + TABLE[1]);
        core::ptr::addr_of_mut!(SPACE).cast::<u8>().write_volatile(1);
        c.read_volatile()
    }
}
#[panic_handler]
fn panic(_: &core::panic::PanicInfo) -> ! { loop {} }
"#;

fn dir() -> PathBuf {
    let d = Path::new(env!("CARGO_TARGET_TMPDIR")).join("real_elf");
    fs::create_dir_all(&d).unwrap();
    d
}
fn program(extra: &[&str], name: &str) -> PathBuf {
    let d = dir();
    let src = d.join("p.rs");
    fs::write(&src, PROGRAM).unwrap();
    let out = d.join(name);
    let mut c = Command::new("rustc");
    c.args(["--edition", "2024", "--target", "aarch64-unknown-none", "-C", "panic=abort", "-C", "opt-level=1", "-C", "relocation-model=static",
            "-C", "link-arg=-zmax-page-size=4096", "-C", "link-arg=-zseparate-loadable-segments"]);
    c.args(extra).arg("-o").arg(&out).arg(&src);
    let r = c.output().unwrap();
    assert!(r.status.success(), "{}", String::from_utf8_lossy(&r.stderr));
    out
}
fn vimage(args: &[&str]) -> std::process::Output { Command::new(env!("CARGO_BIN_EXE_vimage")).args(args).output().unwrap() }

/// The segments as `readelf` gives them: type, offset, va, filesz, memsz, flags.
fn readelf(p: &Path) -> Vec<(u64, u64, u64, u64, String)> {
    let o = Command::new("readelf").args(["-lW"]).arg(p).output().unwrap();
    let hex = |s: &str| u64::from_str_radix(s.trim_start_matches("0x"), 16).unwrap();
    String::from_utf8(o.stdout).unwrap().lines().filter_map(|l| {
        let f: Vec<&str> = l.split_whitespace().collect();
        (f.first() == Some(&"LOAD")).then(|| (hex(f[1]), hex(f[2]), hex(f[4]), hex(f[5]), f[6..f.len() - 1].concat()))
    }).collect()
}

#[test]
fn a_real_program_survives_the_trip() {
    let elf = program(&[], "p");
    let raw = fs::read(&elf).unwrap();
    let out = dir().join("sky1.img");
    let r = vimage(&["sky1", out.to_str().unwrap(), &format!("drv_dpu={}:32768", elf.display())]);
    assert!(r.status.success(), "{}", String::from_utf8_lossy(&r.stderr));

    let b = fs::read(&out).unwrap();
    let bundle = Bundle::parse(&b).unwrap();
    assert_eq!(bundle.chip(), "sky1");
    let i = bundle.find("drv_dpu").unwrap();
    assert_eq!(i.stack, 32768);
    let want = readelf(&elf);
    assert!(want.len() >= 3, "text, read-only data and data: {want:?}");
    let got: Vec<Segment> = i.segments().collect();
    assert_eq!(got.len(), want.len());
    let mut bss = false;
    for (s, (off, va, filesz, memsz, flags)) in got.iter().zip(&want) {
        let lead = va % PAGE;
        assert_eq!(s.va, va - lead);
        assert_eq!(s.mem_len, memsz + lead);
        assert_eq!(s.file_len, filesz + lead);
        let p = i.payload(s);
        assert!(p[..lead as usize].iter().all(|x| *x == 0), "nothing from before the segment");
        assert_eq!(&p[lead as usize..], &raw[*off as usize..(*off + *filesz) as usize], "the bytes are the program's");
        assert_eq!(s.flags & READ != 0, flags.contains('R'));
        assert_eq!(s.flags & WRITE != 0, flags.contains('W'));
        assert_eq!(s.flags & EXEC != 0, flags.contains('E'));
        bss |= memsz > filesz;
    }
    assert!(bss, "the 20,000 zeros aren't in the file");
    assert!(b.len() < 100_000);

    // Nothing in the build is a date or a path: the same input, the same bytes.
    let again = dir().join("again.img");
    assert!(vimage(&["sky1", again.to_str().unwrap(), &format!("drv_dpu={}:32768", elf.display())]).status.success());
    assert_eq!(b, fs::read(&again).unwrap());

    // And the digest is the one the rest of the world computes.
    let o = Command::new("sha256sum").arg("-").stdin(fs::File::open({
        let tail = dir().join("tail");
        fs::write(&tail, &b[40..]).unwrap();
        tail
    }).unwrap()).output().unwrap();
    let hex: String = b[8..40].iter().map(|x| format!("{x:02x}")).collect();
    assert_eq!(&String::from_utf8(o.stdout).unwrap()[..64], hex);

    let l = vimage(&["--list", out.to_str().unwrap()]);
    let text = String::from_utf8(l.stdout).unwrap();
    assert!(text.contains("chip sky1, 1 images") && text.contains("r-x"), "{text}");
}

#[test]
fn what_the_format_cant_carry_is_refused() {
    let out = dir().join("no.img");
    let try_it = |p: &Path| {
        let r = vimage(&["sky1", out.to_str().unwrap(), &format!("x={}", p.display())]);
        assert!(!r.status.success());
        String::from_utf8(r.stderr).unwrap()
    };
    // The real program with one field changed, so that nothing else can be why.
    let raw = fs::read(program(&[], "base")).unwrap();
    let u16_at = |at: usize| u16::from_le_bytes([raw[at], raw[at + 1]]) as usize;
    let phoff = u64::from_le_bytes(raw[32..40].try_into().unwrap()) as usize;
    let (phsize, phnum) = (u16_at(54), u16_at(56));
    let kind = |i: usize| u32::from_le_bytes(raw[phoff + i * phsize..phoff + i * phsize + 4].try_into().unwrap());
    let other = (0..phnum).find(|i| kind(*i) != 1).expect("a header that isn't PT_LOAD");
    let text = (0..phnum).find(|i| kind(*i) == 1 && raw[phoff + i * phsize + 4] & 1 != 0).unwrap();
    let patched = |at: usize, v: &[u8]| {
        let mut b = raw.clone();
        b[at..at + v.len()].copy_from_slice(v);
        let p = dir().join("patched");
        fs::write(&p, b).unwrap();
        p
    };
    assert!(try_it(&patched(16, &[3, 0])).contains("not a static executable"), "ET_DYN");
    assert!(try_it(&patched(18, &[62, 0])).contains("not aarch64"), "x86-64");
    assert!(try_it(&patched(4, &[1])).contains("not 64-bit"));
    assert!(try_it(&patched(phoff + other * phsize, &[2, 0, 0, 0])).contains("V-17"), "PT_DYNAMIC");
    assert!(try_it(&patched(phoff + other * phsize, &[3, 0, 0, 0])).contains("V-17"), "PT_INTERP");
    assert!(try_it(&patched(phoff + other * phsize, &[7, 0, 0, 0])).contains("Q-18"), "PT_TLS");
    assert!(try_it(&patched(phoff + text * phsize + 4, &[7, 0, 0, 0])).contains("Flags"), "writable and executable");
    // Linked over the windows.
    let high = program(&["-C", "link-arg=--image-base=0x400000000"], "high");
    assert!(try_it(&high).contains("NotUser"));
    assert!(try_it(&env::current_exe().unwrap()).contains("x"), "this test, a host program");
    let junk = dir().join("junk");
    fs::write(&junk, b"#!/bin/sh\n").unwrap();
    assert!(try_it(&junk).contains("not ELF"));
    let cut = dir().join("cut");
    fs::write(&cut, &fs::read(program(&[], "q")).unwrap()[..70]).unwrap();
    assert!(try_it(&cut).contains("cut short"));
}
