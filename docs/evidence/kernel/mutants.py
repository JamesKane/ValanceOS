#!/usr/bin/env python3
"""Breaks to the kernel, each of which must be caught: logic by its tests, the
machine's part by booting hostile programs. Run from the repository root.

Boots build in `QK_SPOIL`, which undoes what QEMU's firmware set up, so the kernel's
own setup is what's tested. Some survive on purpose, and each has to say why:

- `the line left as it was found`: it rises once a slice, so edge-triggered behaves
  as level does here. Level is what the timer is, so that's what's set.
- `WXN off`: a second lock behind tables that are already right.
- `the line left high`: lowering it before EOI is for a line that takes time to fall.
  QEMU's falls at once, and the re-arm lowers it anyway before anything's unmasked.
- `the kernel starts unmasked`: firmware leaves interrupts masked and nothing is
  armed yet. This is for firmware that doesn't.
- `EL1 not given the GIC`: firmware at EL2 has set this already, and only code in
  front of it at EL2 could undo that."""
import signal, subprocess, sys
M, L, F, S, Q, A = "kernel/qk-core/src/mmu.rs", "kernel/qk-core/src/load.rs", "kernel/qk-core/src/frames.rs", "kernel/qk-core/src/sys.rs", "kernel/qk-core/src/sched.rs", "kernel/qk-arch-aarch64/src/main.rs"
TEST = "timeout 120 cargo test -q -p qk-core"
BOOT = "STOP=1 timeout 400 python3 -I kernel/run.py"
SURVIVES = {"WXN off", "the line left as it was found", "the line left high", "the kernel starts unmasked", "EL1 not given the GIC"}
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

    ("a queue takes one twice", Q, "if self.len == N || (0..self.len).any(|i| self.ids[(self.head + i) % N] == id) { return false }", "if self.len == N { return false }", TEST),
    ("a full queue takes more", Q, "if self.len == N || (0..self.len).any", "if (0..self.len).any", TEST),
    ("the queue loses its place", Q, "self.head = (self.head + 1) % N;", "self.head = 0;", TEST),
    ("the queue adds in the wrong place", Q, "self.ids[(self.head + self.len) % N] = id;", "self.ids[self.len % N] = id;", TEST),
    ("the slice is the wrong length", Q, "(hz >= SLICES_A_SECOND).then_some(hz / SLICES_A_SECOND)", "(hz >= SLICES_A_SECOND).then_some(hz / 10)", TEST),
    ("a slice of nothing", Q, "(hz >= SLICES_A_SECOND).then_some", "true.then_some", TEST),
    ("the wrong timer line", S, "pub const TIMER_LINE: u32 = 27;", "pub const TIMER_LINE: u32 = 30;", TEST),
    ("spurious taken for a line", S, "1020..=1023 => Irq::Spurious", "1023 => Irq::Spurious", TEST),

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
    ("runs at EL1", A, "s.frame[PSTATE] = 0; // EL0, interrupts on", "s.frame[PSTATE] = 0x3c5;", BOOT),
    ("vector registers not restored", A, "    ldp q0, q1, [x0, #272]\n", "", BOOT),
    ("TPIDR_EL0 not restored", A, "    ldr x1, [x0, #800]\n    msr tpidr_el0, x1\n", "", BOOT),
    ("a call clobbers a register", A, "    ldp x18, x19, [x0, #144]\n", "    ldr x18, [x0, #144]\n", BOOT),
    ("programs run masked", A, "s.frame[PSTATE] = 0; // EL0, interrupts on", "s.frame[PSTATE] = 0x80;", BOOT),
    ("the timer is never armed", A, "        arm(began + slice);\n", "", BOOT),
    ("a call restarts the slice", A, "    unsafe { frame.write(result) };\n    1\n", "    unsafe { frame.write(result) };\n    arm(now() + 0x989680);\n    1\n", BOOT),
    ("half a slice", A, "arm(began + slice);", "arm(began + slice / 2);", BOOT),
    ("EL0 can stop the timer", A, "in(reg) 2u64", "in(reg) 0x302u64", BOOT),
    ("EL0 can't read the clock", A, "in(reg) 2u64", "in(reg) 0u64", BOOT),
    ("EL0 can mask interrupts", A, "1 << 12 | 1 << 19;", "1 << 12 | 1 << 19 | 1 << 9;", BOOT),
    ("WFI waits at EL0", A, "1 << 12 | 1 << 19;", "1 << 12 | 1 << 19 | 1 << 16;", BOOT),
    ("no end of interrupt", A, '"msr cntv_ctl_el0, xzr", "isb", "msr icc_eoir1_el1, {}", in(reg) id', '"msr cntv_ctl_el0, xzr", "isb", "/* {} */", in(reg) id', BOOT),
    ("EOI split by the firmware's mode", A, '"msr icc_bpr1_el1, xzr", "msr icc_ctlr_el1, xzr",', '"msr icc_bpr1_el1, xzr", "mov {t}, #2", "msr icc_ctlr_el1, {t}",', BOOT),
    ("EOI mode left as it was found", A, '"msr icc_bpr1_el1, xzr", "msr icc_ctlr_el1, xzr",', '"msr icc_bpr1_el1, xzr",', BOOT),
    ("the timer left open to EL0", A, '        asm!("msr cntkctl_el1, {}", in(reg) 2u64);\n', "", BOOT),
    ("the line left high", A, '"msr cntv_ctl_el0, xzr", "isb", "msr icc_eoir1_el1, {}", in(reg) id', '"msr icc_eoir1_el1, {}", in(reg) id', BOOT),
    ("the timer left in group 0", A, "    write32(sgi + 0x80, read32(sgi + 0x80) | bit); // group 1\n", "", BOOT),
    ("the timer not enabled", A, "    write32(sgi + 0x100, bit); // enabled\n", "", BOOT),
    ("the CPU masks every priority", A, '"mov {t}, #0xff", "msr icc_pmr_el1, {t}",', '"mov {t}, #0", "msr icc_pmr_el1, {t}",', BOOT),
    ("group 1 off at the CPU", A, '"mov {t}, #1", "msr icc_igrpen1_el1, {t}", "isb",', '"isb",', BOOT),
    ("group 1 off at the distributor", A, "    write32(dist, ctlr | 1 << 4 | 3);\n", "", BOOT),
    ("the redistributor left asleep", A, "    write32(rd + 0x14, read32(rd + 0x14) & !2); // GICR_WAKER: this CPU is awake\n", "", BOOT),
    ("the line left as it was found", A, "    write32(sgi + 0xc04, read32(sgi + 0xc04) & !(2 << ((sys::TIMER_LINE - 16) * 2))); // level\n", "", BOOT),
    ("priority left as it was found", A, "    unsafe { ((sgi + 0x400 + sys::TIMER_LINE as u64) as *mut u8).write_volatile(0x80) };\n", "", BOOT),
    ("EL1 not given the GIC", A, "    msr icc_sre_el2, x9\n", "", BOOT),
    ("the kernel starts unmasked", A, "    msr daifset, #0xf\n", "", BOOT),
    ("the distributor open to EL0", A, "map_range(root, dist.base, dist.size, Access::Device, &mut frames);", "map_range(root, dist.base, dist.size, Access::UserRw, &mut frames);", BOOT),
    ("redistributors open to EL0", A, "map_range(root, redist.base, redist.size, Access::Device, &mut frames);", "map_range(root, redist.base, redist.size, Access::UserRw, &mut frames);", BOOT),
    ("programs reach up into the GIC", A, "let floor = UART.min(dist.base) & !(SPAN - 1);", "let floor = UART & !(SPAN - 1);", BOOT),
    ("state not kept at a switch", A, "        unsafe { ptr::copy_nonoverlapping(frame, s.frame.as_mut_ptr(), FRAME_WORDS) };\n", "", BOOT),
    ("state not brought back", A, "            ptr::copy_nonoverlapping(s.frame.as_ptr(), frame, FRAME_WORDS);\n", "", BOOT),
    ("the frame kept short", A, "ptr::copy_nonoverlapping(frame, s.frame.as_mut_ptr(), FRAME_WORDS)", "ptr::copy_nonoverlapping(frame, s.frame.as_mut_ptr(), FRAME_WORDS - 2)", BOOT),
    ("fpcr not restored", A, "    ldr x1, [x0, #784]\n    msr fpcr, x1\n", "", BOOT),
    ("fpsr not restored", A, "    ldr x1, [x0, #792]\n    msr fpsr, x1\n", "", BOOT),
    ("the flags lost", A, "    ldr x1, [x0, #264]\n    msr spsr_el1, x1\n", "    mov x1, #0\n    msr spsr_el1, x1\n", BOOT),
    ("the stack pointer lost", A, "    ldr x1, [x0, #248]\n    msr sp_el0, x1\n", "", BOOT),
    ("a preempted domain is dropped", A, 'End::Preempted => if !queue.add(i) { die("a domain was queued twice") },', "End::Preempted => {}", BOOT),
    ("the same one runs again", A, 'End::Preempted => if !queue.add(i) { die("a domain was queued twice") },', "End::Preempted => { let n = queue.len(); if !queue.add(i) { die(\"\") } for _ in 0..n { let x = queue.next().unwrap(); queue.add(x); } }", BOOT),
    ("slices not counted", A, "        s.slices += 1;\n", "", BOOT),
    ("anyone can stop the machine", A, "        Call::Stop { .. } if !unsafe { ptr::addr_of!(TOP).read() } => sys::REFUSED,\n", "", BOOT),
    ("stop ignores who's left", A, "if alive <= leave { return end(End::Stop) }", "return end(End::Stop);", BOOT),
    ("WXN off", A, " | 1 << 19;", ";", BOOT),
]
# A failing baseline would make every mutant look caught. Being told to stop has to
# put the file back, or the next run measures a kernel nobody wrote.
signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))
for cmd in (TEST, BOOT):
    if subprocess.run(cmd, shell=True, capture_output=True).returncode != 0: sys.exit(f"the unbroken kernel fails: {cmd}")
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
