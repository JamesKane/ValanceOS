#!/usr/bin/env python3
"""Each break must be caught: the parser's by its tests, the loader's by booting
the real firmware. Run from the repository root.

`cache clean removed` is here to be seen surviving. QEMU has no caches, so nothing
here can catch it, and it needs a board."""
import subprocess, sys
H = "runtime/handoff/src/lib.rs"
L = "boot/loader/src/main.rs"
TEST = "timeout 170 cargo test -q -p handoff"
BOOT = "STOP=1 timeout 400 python3 -I boot/run.py"
EXPECTED_TO_SURVIVE = {"cache clean removed"}
M = [
    ("no length check", H, "if u64_at(bytes, 8) != bytes.len() as u64 { return Err(Bad::Length) }\n", "", TEST),
    ("length_of unbounded", H, "if n > (HEADER + MAX_REGIONS * REGION_BYTES) as u64 { return Err(Bad::Length) }\n", "", TEST),
    ("no reserved check", H, "if bytes[108..HEADER].iter().any(|x| *x != 0) { return Err(Bad::Reserved) }\n", "", TEST),
    ("no region limit", H, "if count > MAX_REGIONS { return Err(Bad::TooMany) }\n", "", TEST),
    ("EL3 allowed", H, "if h.level != 1 && h.level != 2 { return Err(Bad::Level) }", "if h.level == 0 { return Err(Bad::Level) }", TEST),
    ("an all-zero seed allowed", H, " || seed == [0; 32]", "", TEST),
    ("no entropy source needed", H, "h.entropy == 0 || ", "", TEST),
    ("unknown entropy allowed", H, " || h.entropy & !(FROM_FIRMWARE | FROM_CPU | FROM_COUNTER) != 0", "", TEST),
    ("empty regions allowed", H, "if len == 0 { return Err(Bad::Empty) }\n            if !paged(base)", "if !paged(base)", TEST),
    ("no alignment check", H, "if !paged(base) || !paged(len) { return Err(Bad::Unaligned) }\n            base.checked_add", "base.checked_add", TEST),
    ("end wraps", H, "base.checked_add(len).ok_or(Bad::OutOfRange)?;\n            let r =", "let r =", TEST),
    ("overlap allowed", H, "if r.base < l.end() { return Err(Bad::Overlap) }\n", "", TEST),
    ("unmerged allowed", H, "if r.base == l.end() && r.kind == l.kind { return Err(Bad::NotMerged) }\n", "", TEST),
    ("kinds not counted", H, "if bundles != 1 || handoffs != 1 || stacks != 1 || kernels == 0 { return Err(Bad::Count) }\n", "", TEST),
    ("handoff anywhere", H, "if !is(me, &[Kind::Handoff]) { return Err(Bad::Misplaced) }\n", "", TEST),
    ("handoff runs off its region", H, "if me.checked_add(bytes.len() as u64).is_none_or(|e| e > at(me).map_or(0, |r| r.end())) { return Err(Bad::Misplaced) }\n", "", TEST),
    ("bundle anywhere", H, "!is(h.bundle, &[Kind::Bundle]) || ", "", TEST),
    ("bundle runs off its region", H, " || end > at(h.bundle).map_or(0, |r| r.end())", "", TEST),
    ("stack top anywhere", H, "|| at(h.stack_top - 1).map(|r| r.end()) != Some(h.stack_top) ", "", TEST),
    ("tables in free memory", H, "if (h.rsdp != 0 && !is(h.rsdp, &tables)) || (h.dtb != 0 && !is(h.dtb, &tables)) { return Err(Bad::Misplaced) }\n", "", TEST),
    ("claim keeps nothing to the left", H, "self.insert(i, Region { base: r.base, len: base - r.base, kind: r.kind })?;\n                i += 1;", "", TEST),
    ("claim keeps nothing to the right", H, "self.insert(i, Region { base: end, len: r.end() - end, kind: r.kind })?;\n                i += 1;", "", TEST),
    ("claim doesn't merge left", H, "if at > 0 { self.merge_at(at - 1) }\n", "", TEST),
    ("write doesn't check", H, "    Handoff::parse(out)?;\n    Ok(out)", "    Ok(out)", TEST),

    ("MMU left on at EL1", L, '            "mrs x9, sctlr_el1",\n            "bic x9, x9, #1",', '            "mrs x9, sctlr_el1",', BOOT),
    ("data cache left on at EL1", L, '            "mrs x9, sctlr_el1",\n            "bic x9, x9, #1",\n            "bic x9, x9, #4",', '            "mrs x9, sctlr_el1",\n            "bic x9, x9, #1",', BOOT),
    ("EL2 handled as EL1", L, '            "cmp x9, #8",\n            "b.eq 2f",\n', '', BOOT),
    ("interrupts left unmasked", L, '            "msr daifset, #0xf",\n', '', BOOT),
    ("level reported wrong", L, "((v >> 2) & 3) as u32", "let _ = v; 1", BOOT),
    ("the image isn't checked", L, '.map_err(|_| "the boot image is damaged")?;', '.or_else(|_| Bundle::parse(bytes)).unwrap_or_else(|_| loop {});', BOOT),
    ("bss not zeroed", L, "ptr::write_bytes(s.va as *mut u8, 0, len as usize);", "ptr::write_bytes(s.va as *mut u8, 0xaa, len as usize);", BOOT),
    ("segment bytes not copied", L, "ptr::copy_nonoverlapping(kernel.payload(&s).as_ptr(), s.va as *mut u8, s.file_len as usize);", "", BOOT),
    ("a fixed seed", L, "(sha256(&pool), if from == 0 { FROM_COUNTER } else { from })", "let _ = &pool; ([9; 32], if from == 0 { FROM_COUNTER } else { from })", BOOT),
    ("a weak seed called strong", L, "if from == 0 { FROM_COUNTER } else { from }", "from | FROM_FIRMWARE", BOOT),
    ("firmware RNG ignored", L, "== OK { from |= FROM_FIRMWARE }", "== OK { let _ = from; }", BOOT),
    ("stack not claimed", L, "map.claim(stack, kernel.stack, Kind::Stack).map_err(bad)?;\n", "", BOOT),
    ("runtime services called free", L, "5 | 6 => Kind::Runtime,", "5 | 6 => Kind::Free,", BOOT),
    ("cache clean removed", L, "            clean(&spans[..n], bundle_at, bundle_len as u64, block, block_bytes as u64);\n", "", BOOT),
]
bad = 0
for name, path, a, b, cmd in M:
    keep = open(path).read()
    assert keep.count(a) == 1, name
    open(path, "w").write(keep.replace(a, b))
    try: r = subprocess.run(cmd, shell=True, capture_output=True, text=True)
    finally: open(path, "w").write(keep)
    out = r.stdout + r.stderr
    built = "could not compile" not in out
    said = [l.strip() for l in out.splitlines() if "WRONG" in l or "VALANCE-FAIL" in l or "valance:" in l]
    caught = r.returncode != 0 and built
    expected = name in EXPECTED_TO_SURVIVE
    if not built or (not caught and not expected) or (caught and expected): bad += 1
    verdict = "DID NOT BUILD" if not built else "survives, as it must here" if expected and not caught else "caught" if caught else "NOT CAUGHT"
    print(f"{name:34} {verdict:12} {' | '.join(said)[:70]}", flush=True)
print("wrong:", bad)
sys.exit(bad)
