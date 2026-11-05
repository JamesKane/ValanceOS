#!/usr/bin/env python3
"""Each break of a class must be caught, by the spec check or by the sim's proofs.
Run from the repository root. Files are put back whatever happens."""
import subprocess, sys, tempfile
OUT = tempfile.mkdtemp()
C, S = "machine/classes.mach", "machine/sky1.mach"
SPEC = [
    ("a mistyped GCU register", S, "reg gcu_control 0x0d0 rw", "reg gcu_control 0x0d4 rw"),
    ("a mistyped doorbell stride", C, "reg doorbell{n} 0x80000+{n}*0x10000 bell", "reg doorbell{n} 0x80000+{n}*0x1000 bell"),
    ("a mistyped per-LSID register", C, "reg irqhost{n} 0x220+{n}*0x40 bell", "reg irqhost{n} 0x224+{n}*0x40 bell"),
    ("a mistyped per-AS register", C, "reg as_status{n} 0x2428+{n}*0x40 ro", "reg as_status{n} 0x242c+{n}*0x40 ro"),
    ("a mistyped high half", C, "reg l2_ready_hi 0x164 ro", "reg l2_ready_hi 0x168 ro"),
    ("the old VPU clear", C, "reg jobqueue 0x14 rw", "reg irq_clear 0x14 wo\n  reg jobqueue 0x14 rw"),
]
PROOF = [
    ("the old GPU proof", C, "    among mcu_status 0x5\n    clear gpu_status 1\n    eq l2_ready_lo 0\n    eq l2_ready_hi 0\n    eq l2_pwrtrans_lo 0\n    eq l2_pwrtrans_hi 0\n", "    clear as_status0 1\n"),
    ("a fatal MCU counts as stopped", C, "among mcu_status 0x5", "among mcu_status 0xd"),
    ("a running MCU counts as stopped", C, "among mcu_status 0x5", "among mcu_status 0x7"),
    ("GPU active isn't checked", C, "    clear gpu_status 1\n", ""),
    ("L2 on isn't checked", C, "    eq l2_ready_lo 0\n", ""),
    ("L2 changing isn't checked", C, "    eq l2_pwrtrans_lo 0\n", ""),
    ("the high halves aren't checked", C, "    eq l2_ready_hi 0\n", ""),
    ("a queued job isn't checked", C, "    eq jobqueue 0x0f0f0f0f\n", ""),
    ("running cores aren't checked", C, "    nibbles corelsid ncores\n", ""),
    ("no cores counts as idle", "tools/machc/machc.rs", "(1..=8).contains(&n) && ", ""),
    ("TBU modes count as lit", S, "among 0x38", "among 0x3e"),
    ("one display mode isn't lit", S, "among 0x38", "among 0x18"),
]
bad = 0
def put(path, a, b):
    s = open(path).read()
    assert s.count(a) >= 1, a
    open(path, "w").write(s.replace(a, b))
    return s
def run(name, path, a, b, cmd):
    global bad
    keep = put(path, a, b)
    try:
        r = subprocess.run(cmd, shell=True, capture_output=True, text=True)
    finally:
        open(path, "w").write(keep)
    why = [l for l in (r.stdout + r.stderr).splitlines() if "panicked" in l or "the spec says" in l or "not in the spec" in l or l.startswith("error")]
    caught = r.returncode != 0
    if not caught: bad += 1
    print(f"{name:34} {'caught' if caught else 'NOT CAUGHT':11}{(why[1] if len(why) > 1 and 'panicked' in why[0] else why[0] if why else '')[:80]}")
for m in SPEC: run(*m, "python3 -I docs/evidence/classes/check.py")
for m in PROOF: run(*m, f"cd experiments/shape && timeout 280 bash build.sh {OUT}")
print("uncaught:", bad)
sys.exit(bad)
