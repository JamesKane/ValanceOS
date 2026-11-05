#!/usr/bin/env python3
"""Breaks to the kernel, each of which must be caught: logic by its tests, the
machine's part by booting hostile programs. Run from the repository root.

`WXN off` survives on purpose. It's a second lock behind tables that are already
right, so nothing can reach it unless they're wrong."""
import subprocess, sys
M, L, F, S, A = "kernel/qk-core/src/mmu.rs", "kernel/qk-core/src/load.rs", "kernel/qk-core/src/frames.rs", "kernel/qk-core/src/sys.rs", "kernel/qk-arch-aarch64/src/main.rs"
TEST = "timeout 120 cargo test -q -p qk-core"
BOOT = "STOP=1 timeout 400 python3 -I kernel/run.py"
SURVIVES = {"WXN off"}
LIST = [
    ("user code runs at EL1", M, "Access::UserRx => AP_EL0 | AP_RO | PXN,", "Access::UserRx => AP_EL0 | AP_RO,", TEST),
    ("user data can run", M, "Access::UserRw => AP_EL0 | UXN | PXN,", "Access::UserRw => AP_EL0 | PXN,", TEST),
    ("kernel data reachable from EL0", M, "Access::KernelRw => UXN | PXN,", "Access::KernelRw => AP_EL0 | UXN | PXN,", TEST),
    ("kernel code readable from EL0", M, "Access::KernelRx => AP_RO | UXN,", "Access::KernelRx => AP_EL0 | AP_RO | UXN,", TEST),
    ("read-only user pages writable", M, "Access::UserRo => AP_EL0 | AP_RO | UXN | PXN,", "Access::UserRo => AP_EL0 | UXN | PXN,", TEST),
    ("device memory cached", M, "Access::Device => ATTR_DEVICE | UXN | PXN,", "Access::Device => UXN | PXN,", TEST),
    ("no access flag", M, "pa | flags | VALID | PAGE_BIT | AF |", "pa | flags | VALID | PAGE_BIT |", TEST),
    ("a mapping can be replaced", M, "if phys.read(table, i) & VALID != 0 { return Err(No::Taken) }\n", "", TEST),
    ("no check on alignment", M, "if va % PAGE != 0 || pa % PAGE != 0 { return Err(No::Unaligned) }\n", "", TEST),
    ("no check on range", M, "if va >> 48 != 0 || pa & !ADDR != 0 { return Err(No::OutOfRange) }\n", "", TEST),
    ("new tables not zeroed", M, "            phys.zero(t);\n            phys.write(table, i, t | VALID | TABLE);", "            phys.write(table, i, t | VALID | TABLE);", TEST),
    ("a clone shares too much", M, "if level < 2 { copy(", "if level < 1 { copy(", TEST),
    ("mapped means readable", M, "(e & AP_EL0 != 0).then_some((e & ADDR) | (va & (PAGE - 1)))", "Some((e & ADDR) | (va & (PAGE - 1)))", TEST),
    # Not here: wrapping in copy_from_user. An address near 2^64 fails the walk first,
    # so the check can't change an answer, and no test could tell.
    ("the copy stops at a page", M, "let n = ((PAGE - at % PAGE) as usize).min(out.len() - done);", "let n = out.len() - done;", TEST),
    ("no guard page", L, "if end > stack_base - PAGE { return Err(Bad::OverKernel) }", "if end > stack_base { return Err(Bad::OverKernel) }", TEST),
    ("pages not cleared", L, "            phys.zero(page);\n            let at = (va - s.va) as usize;", "            let at = (va - s.va) as usize;", TEST),
    ("everything is writable", L, "else if s.flags & WRITE != 0 { Access::UserRw } else { Access::UserRo }", "else { Access::UserRw }", TEST),
    ("page 0 given out", F, "let next = base.max(PAGE).next_multiple_of(PAGE);", "let next = base.next_multiple_of(PAGE);", TEST),
    ("a data fault is a call", S, "0x15 => Trap::Call,\n        0x20", "0x15 | 0x24 => Trap::Call,\n        0x20", TEST),

    ("kernel pages open to EL0", M, "Access::KernelRo => AP_RO | UXN | PXN,", "Access::KernelRo => AP_EL0 | AP_RO | UXN | PXN,", BOOT),
    ("the UART open to EL0", M, "Access::Device => ATTR_DEVICE | UXN | PXN,", "Access::Device => ATTR_DEVICE | AP_EL0 | UXN | PXN,", BOOT),
    ("user pointers trusted", A, "if mmu::copy_from_user(unsafe { ptr::addr_of!(ROOT).read() }, at, out, &Ram) {", "if { Ram.get(at, out); true } {", BOOT),
    ("no limit on a debug write", A, "        Call::Debug { len, .. } if len > sys::DEBUG_MAX => sys::REFUSED,\n", "", BOOT),
    ("a program's words not marked", A, '                put("[");\n                put(unsafe { ptr::addr_of!(NAME).read() });\n                put("] ");\n', "", BOOT),
    ("control characters pass", A, "let c = if c.is_ascii_graphic() || *c == b' ' { *c } else { b'?' };", "let c = *c;", BOOT),
    ("a fault resumes the program", A, 'Trap::Data => return end(End::Killed("data", far)),', "Trap::Data => return 1,", BOOT),
    ("E2H kept", A, "    mov x9, #(1 << 31)\n    msr hcr_el2, x9", "    mrs x9, hcr_el2\n    orr x9, x9, #(1 << 31)\n    msr hcr_el2, x9", BOOT),
    ("no TLB flush between domains", A, '"msr ttbr0_el1, {}", "isb", "tlbi vmalle1", "dsb nsh", "isb", in(reg) root', '"msr ttbr0_el1, {}", "isb", in(reg) root', BOOT),
    ("one set of tables for all", A, "let Ok(user) = mmu::clone_root(root, &mut Ram, &mut frames) else", "let Ok(user) = Ok::<u64, ()>(root) else", BOOT),
    ("the frame isn't cleared", A, "            ptr::write_bytes(f, 0, FRAME_WORDS);\n", "", BOOT),
    ("runs at EL1", A, "f.add(PSTATE).write(0); // EL0, interrupts on", "f.add(PSTATE).write(0x3c5);", BOOT),
    ("vector registers not restored", A, "    ldp q0, q1, [x0, #272]\n", "", BOOT),
    ("TPIDR_EL0 not restored", A, "    ldr x1, [x0, #800]\n    msr tpidr_el0, x1\n", "", BOOT),
    ("a call clobbers a register", A, "    ldp x18, x19, [x0, #144]\n", "    ldr x18, [x0, #144]\n", BOOT),
    ("WXN off", A, " | 1 << 19;", ";", BOOT),
]
bad = 0
for name, path, a, b, cmd in LIST:
    keep = open(path).read()
    assert keep.count(a) == 1, name
    open(path, "w").write(keep.replace(a, b))
    try: r = subprocess.run(cmd, shell=True, capture_output=True, text=True)
    finally: open(path, "w").write(keep)
    out = r.stdout + r.stderr
    built = "could not compile" not in out
    said = [l.strip() for l in out.splitlines() if ": wanted" in l or "QK-PANIC" in l or "panicked at" in l or ": WRONG" in l]
    caught = r.returncode != 0 and built
    expected = name in SURVIVES
    if not built or caught == expected: bad += 1
    verdict = "DID NOT BUILD" if not built else "survives, as it must" if expected and not caught else "caught" if caught else "NOT CAUGHT"
    print(f"{name:34} {verdict:12} {(said[1] if len(said) > 1 else said[0] if said else '')[:76]}", flush=True)
print("wrong:", bad)
sys.exit(bad)
