#!/usr/bin/env python3
"""Turns each chip's source of addresses into a block map for machc.

A mistyped address would make every check pass on fiction, so maps are imported
and never typed. Only facts are taken: name, base, size.
  sky1  ../linux/arch/arm64/boot/dts/cix/sky1.dtsi (BSD-3-Clause)
  q8b   ../AbyssBSD/docs/boards/radxa-dragon-q8b/dumps/dt/live.dts, from the board
  k3    SpacemiT's manual, section 6.1
"""
import re
from pathlib import Path
ROOT = Path(__file__).resolve().parents[2]
OUT = Path(__file__).resolve().parents[1] / "machine/maps"

def dts(text, addr_cells=2, size_cells=2):
    """Every node with an `@` and a reg property, at any depth. Children of
    buses that aren't memory-mapped (i2c, spmi, ...) have tiny or odd regs and
    are dropped by requiring a plausible base."""
    out, stack = [], []
    for line in text.splitlines():
        s = line.strip()
        m = re.match(r"(?:[\w,-]+:\s*)?([\w,.+-]+)@([0-9a-fA-F,]+)\s*\{", s)
        if m:
            stack.append(m.group(1) + "@" + m.group(2)); continue
        if re.match(r"[\w,.+:\s-]*\{$", s): stack.append(None); continue
        if s.startswith("};") and stack: stack.pop(); continue
        m = re.match(r"reg\s*=\s*(.*?);?$", s)
        if m and stack and stack[-1]:
            cells = [int(x, 16) for x in re.findall(r"0x[0-9a-fA-F]+", m.group(1))]
            n = addr_cells + size_cells
            if not cells or len(cells) % n: continue
            parents = [p for p in stack[:-1] if p]
            if any(re.match(r"(i2c|spi|spmi|pmic|usb|hub|pci|cpu|memory)", p) for p in parents): continue
            for i in range(0, len(cells), n):
                base = cells[i] << 32 | cells[i + 1]
                size = cells[i + 2] << 32 | cells[i + 3]
                if base >= 0x10000 and size:
                    out.append((re.sub(r"\W", "_", stack[-1]) + (f"_{i // n}" if len(cells) > n else ""), base, size))
    return out

def k3():
    t = (ROOT / "spacemit-docs-chip/en/key_stone/k3/k3_docs/k3_usermanual/06_address_map.md").read_text().split("## 6.2")[0]
    out = []
    for line in t.splitlines():
        c = [x.strip() for x in line.split("|")]
        if len(c) < 4 or not c[2].startswith("0x"): continue
        name = re.sub(r"\s*\(.*?\)\s*$", "", c[1])
        if name.lower().startswith("reserved"): continue
        out.append((re.sub(r"\W", "_", name), int(c[2].replace("_", ""), 16), int(c[3].replace("_", ""), 16)))
    return out

maps = {
    "sky1": dts((ROOT / "linux/arch/arm64/boot/dts/cix/sky1.dtsi").read_text()),
    "q8b": dts((ROOT / "AbyssBSD/docs/boards/radxa-dragon-q8b/dumps/dt/live.dts").read_text()),
    "k3": k3(),
}
for name, blocks in maps.items():
    seen, lines = {}, []
    for n, b, s in sorted(blocks, key=lambda x: x[1]):
        seen[n] = seen.get(n, 0) + 1
        lines.append(f"{n}{'' if seen[n] == 1 else '_' + str(seen[n])} {b:#x} {s:#x}")
    (OUT / f"{name}.map").write_text("\n".join(lines) + "\n")
    print(name, len(lines))
