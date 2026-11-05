#!/usr/bin/env python3
"""Compile-fail cases for the design's Rust API (S: Sky1; B: the other boards; C: run-time creation; I: calls, the wait and Links), on the method of experiments/enforce.

A case marks lines `// @bad` or `// @ok`. The bad variant drops the @ok lines,
the control the @bad ones.  rejected = control builds, bad doesn't.
"""
import re, subprocess, sys, tempfile
from pathlib import Path
HERE = Path(__file__).resolve().parent

def sh(cmd, cwd):
    p = subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    return p.returncode, p.stdout
def variant(t, drop):
    return "\n".join(l for l in t.splitlines() if not l.rstrip().endswith(drop)) + "\n"
def first_error(o):
    for l in o.splitlines():
        if l.startswith("error"): return l[:100]
    return o[:100]

with tempfile.TemporaryDirectory() as t:
    d = Path(t)
    rc, out = sh(["bash", str(HERE / "build.sh"), t], d)
    if rc: sys.exit(out)
    tsv, bad = [], 0
    for f in sorted((HERE / "cases").glob("[SBCI]*.rs")):
        res = []
        for drop in ("@bad", "@ok"):
            (d / "case.rs").write_text(variant(f.read_text(), drop))
            res.append(sh(["rustc", "--edition", "2024", "--target", "aarch64-unknown-none", "--crate-type", "lib",
                           "--crate-name", "case", "-C", "panic=abort", "-O", "--emit=obj", "-L", ".",
                           "--extern", "qos=libqos.rlib", "--extern", "classes=libclasses.rlib", "--extern", "sky1=libsky1.rlib",
                           "--extern", "q8b=libq8b.rlib", "--extern", "k3=libk3.rlib", "--extern", "drv_dpu=libdrv_dpu.rlib",
                           "--extern", "drv_vpu=libdrv_vpu.rlib", "-A", "warnings", "case.rs"], d))
        (ok_rc, ok_out), (bad_rc, bad_out) = res
        if ok_rc: r, e = "invalid", first_error(ok_out)
        elif bad_rc: r, e = "rejected", first_error(bad_out)
        else: r, e = "accepted", ""
        bad += r != "rejected"
        tsv.append(f"{f.stem}\t{r}\t{e}")
        print(f"{f.stem} {r:9}{e}")
(HERE / "results.tsv").write_text("\n".join(tsv) + "\n")
sys.exit(bad)
