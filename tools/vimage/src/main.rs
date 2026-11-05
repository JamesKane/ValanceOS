//! ELF in, a bundle out, so that the kernel needs no ELF parser (G.6).
//!
//!     vimage <chip> <out> name=program[:stack-bytes] ...
//!     vimage --list <bundle>
//!
//! A program must be static, for this machine, and linked below `USER_TOP`. What
//! the format can't carry yet is refused, not dropped.
use bootimage::{*, write::{Part, bundle, image}};
use std::{env, fs, process};

const DEFAULT_STACK: u64 = 64 * 1024;
const EM_AARCH64: u16 = 183;
const ET_EXEC: u16 = 2;
const PT_LOAD: u32 = 1;
const PT_DYNAMIC: u32 = 2;
const PT_INTERP: u32 = 3;
const PT_TLS: u32 = 7;

fn u16_at(b: &[u8], at: usize) -> Option<u16> { Some(u16::from_le_bytes(b.get(at..at + 2)?.try_into().ok()?)) }
fn u32_at(b: &[u8], at: usize) -> Option<u32> { Some(u32::from_le_bytes(b.get(at..at + 4)?.try_into().ok()?)) }
fn u64_at(b: &[u8], at: usize) -> Option<u64> { Some(u64::from_le_bytes(b.get(at..at + 8)?.try_into().ok()?)) }

/// A PT_LOAD, moved down to its page. What precedes it in that page is zero, so
/// no ELF header or neighbouring section comes along.
struct Load { va: u64, mem_len: u64, flags: u32, data: Vec<u8> }

fn read_elf(b: &[u8]) -> Result<(u64, Vec<Load>), String> {
    let short = || "the file is cut short".to_string();
    if b.get(..4) != Some(b"\x7fELF") { return Err("not ELF".into()) }
    if b.get(4) != Some(&2) || b.get(5) != Some(&1) { return Err("not 64-bit little-endian".into()) }
    if u16_at(b, 16).ok_or_else(short)? != ET_EXEC { return Err("not a static executable (ET_EXEC)".into()) }
    if u16_at(b, 18).ok_or_else(short)? != EM_AARCH64 { return Err("not aarch64".into()) }
    let entry = u64_at(b, 24).ok_or_else(short)?;
    let phoff = u64_at(b, 32).ok_or_else(short)? as usize;
    let phentsize = u16_at(b, 54).ok_or_else(short)? as usize;
    let phnum = u16_at(b, 56).ok_or_else(short)? as usize;
    let mut loads = vec![];
    for i in 0..phnum {
        let at = phoff.checked_add(i.checked_mul(phentsize).ok_or_else(short)?).ok_or_else(short)?;
        let kind = u32_at(b, at).ok_or_else(short)?;
        match kind {
            PT_DYNAMIC | PT_INTERP => return Err("dynamically linked: native programs are static (V-17)".into()),
            PT_TLS => return Err("has thread-local data, which needs Q-18".into()),
            PT_LOAD => {}
            _ => continue,
        }
        let pf = u32_at(b, at + 4).ok_or_else(short)?;
        let (off, va) = (u64_at(b, at + 8).ok_or_else(short)?, u64_at(b, at + 16).ok_or_else(short)?);
        let (filesz, memsz) = (u64_at(b, at + 32).ok_or_else(short)?, u64_at(b, at + 40).ok_or_else(short)?);
        if memsz == 0 { continue }
        let bytes = b.get(off as usize..(off + filesz) as usize).ok_or_else(short)?;
        let lead = va % PAGE;
        let mut data = vec![0u8; lead as usize];
        data.extend_from_slice(bytes);
        // ELF says X = 1, W = 2, R = 4.
        let flags = (pf & 4 != 0) as u32 * READ | (pf & 2 != 0) as u32 * WRITE | (pf & 1 != 0) as u32 * EXEC;
        loads.push(Load { va: va - lead, mem_len: memsz + lead, flags, data });
    }
    loads.sort_by_key(|l| l.va);
    Ok((entry, loads))
}

fn pack(path: &str, stack: u64) -> Result<Vec<u8>, String> {
    let b = fs::read(path).map_err(|e| format!("{path}: {e}"))?;
    let (entry, loads) = read_elf(&b).map_err(|e| format!("{path}: {e}"))?;
    let parts: Vec<Part> = loads.iter().map(|l| Part { va: l.va, mem_len: l.mem_len, flags: l.flags, data: &l.data }).collect();
    image(entry, stack, &parts).map_err(|e| format!("{path}: {e:?}"))
}

fn list(path: &str) -> Result<(), String> {
    let b = fs::read(path).map_err(|e| format!("{path}: {e}"))?;
    let x = Bundle::parse(&b).map_err(|e| format!("{path}: {e:?}"))?;
    println!("chip {}, {} images, {} bytes", x.chip(), x.len(), b.len());
    for n in x.names() {
        let i = x.find(n).ok_or("an image went missing")?;
        println!("{n}: entry {:#x}, stack {:#x}", i.entry, i.stack);
        for s in i.segments() {
            let f = |bit, c| if s.flags & bit != 0 { c } else { '-' };
            println!("  {:#x} {:#x} file {:#x} {}{}{}", s.va, s.mem_len, s.file_len, f(READ, 'r'), f(WRITE, 'w'), f(EXEC, 'x'));
        }
    }
    Ok(())
}

fn run() -> Result<(), String> {
    let a: Vec<String> = env::args().skip(1).collect();
    if a.first().map(String::as_str) == Some("--list") { return list(a.get(1).ok_or("--list <bundle>")?) }
    if a.len() < 3 { return Err("usage: vimage <chip> <out> name=program[:stack-bytes] ... | vimage --list <bundle>".into()) }
    let mut packed: Vec<(String, Vec<u8>)> = vec![];
    for x in &a[2..] {
        let (name, rest) = x.split_once('=').ok_or_else(|| format!("{x}: want name=program"))?;
        let (path, stack) = match rest.rsplit_once(':') {
            Some((p, s)) => (p, s.parse::<u64>().map_err(|_| format!("{x}: a stack is a number of bytes"))?),
            None => (rest, DEFAULT_STACK),
        };
        packed.push((name.to_string(), pack(path, stack)?));
    }
    let refs: Vec<(&str, &[u8])> = packed.iter().map(|(n, b)| (n.as_str(), b.as_slice())).collect();
    let out = bundle(&a[0], &refs).map_err(|e| format!("{e:?}"))?;
    fs::write(&a[1], out).map_err(|e| format!("{}: {e}", a[1]))
}

fn main() {
    if let Err(e) = run() {
        eprintln!("vimage: {e}");
        process::exit(1);
    }
}
