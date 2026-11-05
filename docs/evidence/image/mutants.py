#!/usr/bin/env python3
"""Each check in the parser guards memory the kernel is about to write, so each
is removed in turn and a test must notice. Run from the repository root."""
import subprocess, sys
L = "runtime/bootimage/src/lib.rs"
H = "runtime/bootimage/src/sha256.rs"
W = "runtime/bootimage/src/write.rs"
T = "tools/vimage/src/main.rs"
CMD = "timeout 170 cargo test -q -p bootimage -p vimage"
M = [
    ("no length check", L, "if u64_at(bytes, 8) != bytes.len() as u64 { return Err(Bad::Length) }\n", ""),
    ("no reserved header check", L, "if !zero(&bytes[36..IMAGE_HEADER]) { return Err(Bad::Reserved) }\n", ""),
    ("no segment limit", L, "if count > MAX_SEGMENTS { return Err(Bad::TooMany) }\n", ""),
    ("no stack check", L, "if stack == 0 || !paged(stack) || stack > MAX_STACK { return Err(Bad::Stack) }\n", ""),
    ("no alignment check", L, "if !paged(s.va) || !paged(s.file_off) { return Err(Bad::Unaligned) }\n", ""),
    ("va wraps", L, "let end = s.va.checked_add(s.mem_len).ok_or(Bad::OutOfRange)?;", "let end = s.va.wrapping_add(s.mem_len);"),
    ("page 0 allowed", L, "if s.va < PAGE || end > USER_TOP { return Err(Bad::NotUser) }", "if end > USER_TOP { return Err(Bad::NotUser) }"),
    ("no user limit", L, "if s.va < PAGE || end > USER_TOP { return Err(Bad::NotUser) }", "if s.va < PAGE { return Err(Bad::NotUser) }"),
    ("file longer than memory", L, "if s.file_len > s.mem_len { return Err(Bad::TooLong) }\n", ""),
    ("file end wraps", L, "let file_end = s.file_off.checked_add(s.file_len).ok_or(Bad::OutOfRange)?;", "let file_end = s.file_off.wrapping_add(s.file_len);"),
    ("no bound on the file", L, "if file_end > bytes.len() as u64 { return Err(Bad::OutOfRange) }\n", ""),
    ("W^X dropped", L, " || s.flags & (WRITE | EXEC) == WRITE | EXEC", ""),
    ("unknown flags allowed", L, "s.flags & !(READ | WRITE | EXEC) != 0 || ", ""),
    ("segments may overlap", L, "if s.va < last_end || s.file_off < next_file { return Err(Bad::Overlap) }\n", ""),
    ("end not rounded to a page", L, "last_end = end.next_multiple_of(PAGE);", "last_end = end;"),
    ("entry anywhere", L, "if !entered { return Err(Bad::Entry) }\n", ""),
    ("entry in data", L, "if s.flags & EXEC != 0 && entry >= s.va", "if entry >= s.va"),
    ("entry past the file bytes", L, "entry - s.va < s.file_len", "entry - s.va < s.mem_len"),
    ("trailing bytes allowed", L, "if next_file != bytes.len() as u64 { return Err(Bad::Length) }\n        Ok(image)", "Ok(image)"),
    ("no digest check", L, "if sha256(&bytes[40..]) != bytes[8..40] { return Err(Bad::Digest) }\n", ""),
    ("digest skips the length", L, "if sha256(&bytes[40..]) != bytes[8..40]", "if sha256(&bytes[48..]) != bytes[8..40]"),
    ("names may repeat", L, "if raw <= last_name { return Err(Bad::Name) }", "if raw < last_name { return Err(Bad::Name) }"),
    ("images may overlap", L, "if off != next { return Err(Bad::Overlap) }\n", ""),
    ("images not checked", L, "Image::parse(&bytes[off as usize..end as usize])?;\n", ""),
    ("any chip accepted", L, "if self.chip() == chip { Ok(()) } else { Err(Bad::Chip) }", "let _ = chip; Ok(())"),
    ("padding off by one", H, "if rest.len() < 56 { 64 } else { 128 }", "if rest.len() < 55 { 64 } else { 128 }"),
    ("order changes the bytes", W, "    sorted.sort_by_key(|x| x.0);\n", ""),
    ("TLS dropped silently", T, 'PT_TLS => return Err("has thread-local data, which needs Q-18".into()),\n', ""),
    ("leading bytes not zeroed", T, "let mut data = vec![0u8; lead as usize];\n        data.extend_from_slice(bytes);", "let mut data = b[off as usize - lead as usize..off as usize].to_vec();\n        data.extend_from_slice(bytes);"),
    ("ELF flags misread", T, "(pf & 2 != 0) as u32 * WRITE | (pf & 1 != 0) as u32 * EXEC", "(pf & 1 != 0) as u32 * WRITE | (pf & 2 != 0) as u32 * EXEC"),
]
bad = 0
for name, path, a, b in M:
    keep = open(path).read()
    assert keep.count(a) == 1, name
    open(path, "w").write(keep.replace(a, b))
    try: r = subprocess.run(CMD, shell=True, capture_output=True, text=True)
    finally: open(path, "w").write(keep)
    out = r.stdout + r.stderr
    built = "could not compile" not in out
    fails = [l.split()[1] for l in out.splitlines() if l.startswith("test ") and l.endswith("FAILED")]
    who = [l for l in out.splitlines() if l.startswith("    ") and "::" not in l and "_" in l][:2]
    if r.returncode == 0 or not built: bad += 1
    print(f"{name:32} {'DID NOT BUILD' if not built else 'caught' if r.returncode else 'NOT CAUGHT':11}{' '.join(x.strip() for x in who)[:64]}", flush=True)
print("uncaught:", bad)
sys.exit(bad)
