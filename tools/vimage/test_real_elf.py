#!/usr/bin/env python3
"""Integration test for C23 vimage against a real AArch64 ELF compiled by Clang."""
import os, subprocess, sys, tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
VIMAGE = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "build/vimage"

PROGRAM = r"""
#include <stdint.h>
static const uint32_t TABLE[4] = {0xdeadbeefu, 2, 3, 4};
static volatile uint32_t COUNTER = 7;
static volatile uint8_t SPACE[20000];
uint32_t _start(void) {
    COUNTER = COUNTER + TABLE[1];
    SPACE[0] = 1;
    return COUNTER;
}
"""

def build_elf(d: Path, name: str, target="aarch64-none-elf", extra=()):
    src = d / "p.c"
    src.write_text(PROGRAM)
    obj = d / f"{name}.o"
    out = d / name
    subprocess.run([
        "clang", f"--target={target}", "-std=c23", "-ffreestanding",
        "-fno-pic", "-fno-pie", "-fno-stack-protector", "-O1",
        "-c", str(src), "-o", str(obj),
    ], check=True)
    subprocess.run([
        "ld.lld", "-nostdlib", "-static", "-z", "max-page-size=4096",
        "-z", "separate-loadable-segments", "--entry=_start", *extra,
        str(obj), "-o", str(out),
    ], check=True)
    return out

def run_vimage(*args):
    return subprocess.run([str(VIMAGE), *args], capture_output=True, text=True)

with tempfile.TemporaryDirectory() as td:
    d = Path(td)
    elf = build_elf(d, "p")
    out = d / "sky1.img"
    r = run_vimage("sky1", str(out), f"drv_dpu={elf}:32768")
    assert r.returncode == 0, r.stderr

    again = d / "again.img"
    r2 = run_vimage("sky1", str(again), f"drv_dpu={elf}:32768")
    assert r2.returncode == 0, r2.stderr
    assert out.read_bytes() == again.read_bytes(), "not reproducible"

    b = out.read_bytes()
    assert len(b) < 100_000
    import hashlib
    assert hashlib.sha256(b[40:]).digest() == b[8:40], "digest mismatch"

    l = run_vimage("--list", str(out))
    assert l.returncode == 0 and "chip sky1, 1 images" in l.stdout and "r-x" in l.stdout, l.stdout

    # Refusals
    raw = elf.read_bytes()
    phoff = int.from_bytes(raw[32:40], "little")
    phsize = int.from_bytes(raw[54:56], "little")
    phnum = int.from_bytes(raw[56:58], "little")
    kinds = [int.from_bytes(raw[phoff + i * phsize:phoff + i * phsize + 4], "little") for i in range(phnum)]
    text = next(i for i, k in enumerate(kinds) if k == 1 and (raw[phoff + i * phsize + 4] & 1))
    other = next((i for i, k in enumerate(kinds) if k != 1), None)

    def try_patched(at, val):
        mut = bytearray(raw)
        mut[at:at + len(val)] = val
        p = d / "patched"
        p.write_bytes(mut)
        res = run_vimage("sky1", str(d / "no.img"), f"x={p}")
        assert res.returncode != 0
        return res.stderr

    assert "not a static executable" in try_patched(16, bytes([3, 0]))
    assert "not aarch64" in try_patched(18, bytes([62, 0]))
    assert "not 64-bit" in try_patched(4, bytes([1]))
    if other is not None:
        assert "V-17" in try_patched(phoff + other * phsize, bytes([2, 0, 0, 0]))
        assert "V-17" in try_patched(phoff + other * phsize, bytes([3, 0, 0, 0]))
        assert "Q-18" in try_patched(phoff + other * phsize, bytes([7, 0, 0, 0]))
    assert "Flags" in try_patched(phoff + text * phsize + 4, bytes([7, 0, 0, 0]))

    high = build_elf(d, "high", extra=("--image-base=0x400000000",))
    res = run_vimage("sky1", str(d / "no.img"), f"x={high}")
    assert res.returncode != 0 and "NotUser" in res.stderr, res.stderr

    junk = d / "junk"
    junk.write_text("#!/bin/sh\n")
    res = run_vimage("sky1", str(d / "no.img"), f"x={junk}")
    assert res.returncode != 0 and "not ELF" in res.stderr

    cut = d / "cut"
    cut.write_bytes(raw[:70])
    res = run_vimage("sky1", str(d / "no.img"), f"x={cut}")
    assert res.returncode != 0 and "cut short" in res.stderr

    rv_elf = build_elf(d, "rv", target="riscv64-none-elf")
    rv_out = d / "k3.img"
    r_rv = run_vimage("k3", str(rv_out), f"drv={rv_elf}:32768")
    assert r_rv.returncode == 0, r_rv.stderr
    l_rv = run_vimage("--list", str(rv_out))
    assert l_rv.returncode == 0 and "chip k3, 1 images" in l_rv.stdout, l_rv.stdout

    unk = run_vimage("virt-rv64", str(d / "unk.img"), f"a={rv_elf}")
    assert unk.returncode != 0 and "unknown chip" in unk.stderr, unk.stderr

    mix = run_vimage("virt", str(d / "mix.img"), f"a={elf}", f"b={rv_elf}")
    assert mix.returncode != 0 and "riscv64 ELF does not match chip virt (expected aarch64)" in mix.stderr, mix.stderr

    wrong_chip1 = run_vimage("virt", str(d / "bad1.img"), f"k={rv_elf}")
    assert wrong_chip1.returncode != 0 and "riscv64 ELF does not match chip virt (expected aarch64)" in wrong_chip1.stderr, wrong_chip1.stderr

    wrong_chip2 = run_vimage("virt_rv64", str(d / "bad2.img"), f"k={elf}")
    assert wrong_chip2.returncode != 0 and "aarch64 ELF does not match chip virt_rv64 (expected riscv64)" in wrong_chip2.stderr, wrong_chip2.stderr

print("vimage: all real_elf tests passed")
