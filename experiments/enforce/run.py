#!/usr/bin/env python3
"""Runs each invariant's bad and control programs through each compiler.

A case file marks lines `// @bad` or `// @ok`. The bad variant drops the @ok
lines, the control drops the @bad ones.
  rejected: control compiles, bad doesn't   (the compiler enforces it)
  accepted: both compile                    (nothing stops the mistake)
  invalid:  the control doesn't compile     (the test is wrong: fix it)
Usage: run.py [language ...]
"""
import os, re, shutil, subprocess, sys, tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
SWIFT = Path.home() / ".local/share/swiftly/toolchains/6.4.1/usr/bin/swiftc"
CASES = "E01 E02 E03 E04 E05 E06 E07 E08 E09 E10 E11 E12 E13 E14 E15 E16 E17 E18".split()

def sh(cmd, cwd):
    p = subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=180)
    return p.returncode, p.stdout

def rust_prep(d):
    return sh(["rustc", "--edition", "2024", "--target", "aarch64-unknown-none", "--crate-type", "rlib",
               "--crate-name", "model", "-C", "panic=abort", "-O", str(HERE / "rust/model.rs"), "-o", "libmodel.rlib"], d)
def rust(d, src):
    (d / "case.rs").write_text(src)
    return sh(["rustc", "--edition", "2024", "--target", "aarch64-unknown-none", "--crate-type", "lib",
               "--crate-name", "case", "-C", "panic=abort", "-O", "--emit=obj", "-L", ".", "--extern", "model=libmodel.rlib",
               "-A", "warnings", "case.rs"], d)

SWIFT_FLAGS = ["-target", "aarch64-none-none-elf", "-enable-experimental-feature", "Embedded",
               "-enable-experimental-feature", "Lifetimes", "-enable-experimental-feature", "LifetimeDependence",
               "-swift-version", "6", "-strict-memory-safety", "-Werror", "StrictMemorySafety",
               "-wmo", "-parse-as-library", "-O", "-c", "-module-name", "Probe"]
def swift(d, src):
    (d / "case.swift").write_text(src)
    return sh([str(SWIFT), *SWIFT_FLAGS, str(HERE / "swift/model.swift"), "case.swift", "-o", "out.o"], d)

def zig(d, src):
    shutil.copy(HERE / "zig/model.zig", d / "model.zig")
    (d / "case.zig").write_text(src)
    return sh(["zig", "build-obj", "-target", "aarch64-freestanding-none", "-O", "ReleaseSmall", "case.zig"], d)

def cpp(d, src):
    (d / "case.cpp").write_text(src)
    return sh(["g++", "-std=c++26", "-freflection", "-fno-exceptions", "-fno-rtti", "-O2", "-Wall", "-Wextra", "-Werror",
               "-Wno-unused", "-I", str(HERE / "cpp"), "-c", "case.cpp", "-o", "out.o"], d)

ADA_FLAGS = ["-c", "-gnat2022", "-gnatwa", "-gnatwF", "-gnatwU", "-gnatwe", "-O2"]
def ada_prep(d):
    for u in ("model.adb", "model-mmio.adb", "model-dpu_unit.adb", "model-nvme_unit.adb"):
        rc, out = sh(["/usr/bin/gcc", "-c", "-gnat2022", "-gnatwa", "-gnatwF", "-gnatwU", "-gnatwe", "-gnatwR", "-I" + str(HERE / "ada"), str(HERE / "ada" / u)], d)
        if rc: return rc, out
    return 0, ""
def ada(d, src):
    c = d / "case"
    c.mkdir(exist_ok=True)
    (c / "case_body.adb").write_text(src)
    return sh(["/usr/bin/gcc", *ADA_FLAGS, f"-gnatec={HERE / 'ada/driver.adc'}", "-I" + str(HERE / "ada"), "case_body.adb"], c)

ODIN = os.environ.get("ODIN", "/opt/odin/odin")
def odin(d, src):
    c = d / "probe_case"
    c.mkdir(exist_ok=True)
    (c / "case.odin").write_text(src)
    return sh([ODIN, "build", "probe_case", "-build-mode:obj", "-target:freestanding_arm64", "-no-entry-point", "-o:speed",
               "-vet-shadowing", "-vet-using-stmt", "-vet-cast", "-warnings-as-errors",
               f"-collection:probe={HERE / 'odin'}", "-out:out.o"], d)

LANGS = {"rust": (rust, "rs", rust_prep), "swift": (swift, "swift", None), "zig": (zig, "zig", None), "cpp": (cpp, "cpp", None),
         "odin": (odin, "odin", None), "ada": (ada, "adb", ada_prep)}

def variant(text, drop):
    return "\n".join(l for l in text.splitlines() if not l.rstrip().endswith(drop)) + "\n"

def first_error(out):
    for l in out.splitlines():
        if re.search(r"\berror\b", l):
            return re.sub(r"\s+", " ", l.strip())[:110]
    return out.strip().splitlines()[0][:110] if out.strip() else ""

def main():
    langs = sys.argv[1:] or list(LANGS)
    rows = {}
    for lang in langs:
        fn, ext, prep = LANGS[lang]
        with tempfile.TemporaryDirectory() as t:
            d = Path(t)
            if prep:
                rc, out = prep(d)
                if rc: sys.exit(out)
            for c in CASES:
                f = HERE / lang / "cases" / f"{c}.{ext}"
                if not f.exists():
                    rows[c, lang] = ("missing", ""); continue
                text = f.read_text()
                ok_rc, ok_out = fn(d, variant(text, "@bad"))
                bad_rc, bad_out = fn(d, variant(text, "@ok"))
                if ok_rc: r = ("invalid", first_error(ok_out))
                elif bad_rc: r = ("rejected", first_error(bad_out))
                else: r = ("accepted", "")
                rows[c, lang] = r
                print(f"{lang:6}{c} {r[0]:9}{r[1]}", flush=True)
    path = HERE / "results.tsv"
    if path.exists():
        for line in path.read_text().splitlines():
            c, l, s, e = line.split("\t")
            rows.setdefault((c, l), (s, e))
    order = list(LANGS)
    with open(path, "w") as o:
        for (c, l), (s, e) in sorted(rows.items(), key=lambda kv: (kv[0][0], order.index(kv[0][1]))):
            o.write(f"{c}\t{l}\t{s}\t{e}\n")

main()
