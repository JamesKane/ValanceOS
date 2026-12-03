#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Writes build/compile_commands.json from the Makefile's own commands, so clangd sees
each file with the target and flags it is really built with. Run by `make compdb`.

A file built more than one way (the boot image parser goes into the host tools, the
loader and the kernel) gets one entry for each. clangd takes the first, so they are
ordered: with seeded flaws switched on, then kernel, then loader, then host."""
import json, shlex, subprocess, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
COMPILERS = ("gcc", "clang", "cc")
SOURCES = (".c", ".S", ".s")


def entries(line):
    try:
        argv = shlex.split(line)
    except ValueError:
        return
    if not argv or not Path(argv[0]).name.startswith(COMPILERS):
        return
    flags, srcs, skip = [], [], False
    for a in argv[1:]:
        if skip:
            skip = False
        elif a == "-o":
            skip = True
        elif a == "-c":
            pass
        elif a.endswith(SOURCES) and not a.startswith("-"):
            srcs.append(a)
        else:
            flags.append(a)
    for s in srcs:
        yield {"directory": str(ROOT), "file": s, "arguments": [argv[0], *flags, "-c", s]}


# Built by kernel/run.py, once for each probe, and so not in the Makefile. The editor
# sees the last probe's variant.
EXTRA = [
    ("user/probe/probe.c", "clang --target=aarch64-none-elf -std=c23 -ffreestanding -fno-stack-protector "
                           "-fno-pic -fno-pie -O1 -DPROBE_last -Wall -Wextra -Werror"),
]


def rank(e):
    a = e["arguments"]
    return (
        "-DQK_CHECK_FLAWS" not in a,
        "--target=aarch64-none-elf" not in a,
        "--target=aarch64-unknown-windows" not in a,
    )


def main():
    out = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "build" / "compile_commands.json"
    make = subprocess.run(["make", "-B", "-n", "--no-print-directory", "build-all"], cwd=ROOT,
                          stdout=subprocess.PIPE, text=True, check=True)
    found = [e for line in make.stdout.splitlines() for e in entries(line)]
    for src, cmd in EXTRA:
        found.append({"directory": str(ROOT), "file": src, "arguments": [*cmd.split(), "-c", src]})
    found.sort(key=lambda e: (e["file"], rank(e)))
    if not found:
        sys.exit("compdb: make printed no compile commands")
    out.parent.mkdir(parents=True, exist_ok=True)
    text = json.dumps(found, indent=1) + "\n"
    if not out.exists() or out.read_text() != text:
        out.write_text(text)


main()
