#!/usr/bin/env python3
"""Holds every register in a class, and every interrupt line in sky1.mach, to the
spec's own tables. A mistyped offset or line passes every other check, as a
mistyped address would, so nothing here trusts what was typed.

    python3 docs/evidence/classes/check.py [machine-dir]

Run from the repository root. Prints what disagrees or can't be found.
"""
import re, sys
from pathlib import Path
SPECS = Path("../chinese-wall/specs")
MACHINE = Path(sys.argv[1] if len(sys.argv) > 1 else "machine")

def rows(path):
    """(name, offset) for every table row that starts with an offset and a name."""
    out = {}
    for l in (SPECS / path).read_text().splitlines():
        m = re.match(r"\|\s*`(\+?0x[0-9A-Fa-f]+)`(?:[–-]`0x[0-9A-Fa-f]+`)?\s*\|\s*`([A-Z0-9_]+)(?:\[[^`]*)?`", l)
        if m: out.setdefault(m[2], (m[1].startswith("+"), int(m[1].lstrip("+"), 16)))
    return out

def block(text):
    """From `class X ... {` to its closing brace, counting lines that open and close."""
    depth, out = 0, []
    for l in text.splitlines():
        out.append(l)
        t = l.split(" #")[0].strip()
        if t.endswith("{"): depth += 1
        if t == "}":
            depth -= 1
            if depth == 0: break
    return "\n".join(out)

def regs(text, cls):
    """A class's `reg` lines, with `for` loops left in: (name, expression)."""
    body = text[text.index(f"class {cls} "):]
    body = block(body)
    out, loop = [], None
    for l in body.splitlines():
        f = l.split()
        if len(f) >= 4 and f[0] == "for": loop = int(f[3].split("..")[1])
        elif f[:1] == ["}"]: loop = None
        elif f[:1] == ["reg"]:
            for n in range(loop or 1):
                out.append((f[1].replace("{n}", str(n)), eval(f[2].replace("{n}", str(n))), f[1]))
    return out

wrong = checked = 0
def say(cls, reg, why):
    global wrong
    wrong += 1
    print(f"{cls}.{reg}: {why}")
def compare(cls, reg, got, want):
    global checked
    checked += 1
    if got != want: say(cls, reg, f"{got:#x}, and the spec says {want:#x}")

# The DPU's GCU. Its IRQ block is the common block header, at the same offsets.
gcu = rows("linlon-dpu/02-register-map.md")
sky1 = (MACHINE / "sky1.mach").read_text()
for name, off, _ in regs(sky1, "LinlonD6"):
    up = name.upper()
    if up in gcu: compare("LinlonD6", name, off, gcu[up][1])
    elif up.removeprefix("GCU_") in gcu: compare("LinlonD6", name, off, gcu[up.removeprefix("GCU_")][1])
    else: say("LinlonD6", name, "not in the spec's tables")

classes = (MACHINE / "classes.mach").read_text()
vpu = rows("linlon-vpu/01-registers.md")
for name, off, raw in regs(classes, "LinlonV"):
    if "{n}" in raw:
        m = re.fullmatch(r"(.+?)(\d)", name)
        spec = vpu.get(m[1].upper())
        if spec and spec[0]: compare("LinlonV", name, off, 0x200 + 0x40 * int(m[2]) + spec[1])
        else: say("LinlonV", name, "not in the spec's per-LSID table")
    elif name.upper() in vpu: compare("LinlonV", name, off, vpu[name.upper()][1])
    else: say("LinlonV", name, "not in the spec's tables")

mali = rows("panthor/02-register-map.md")
mali.update({"MCU_CONTROL": (False, 0x700), "MCU_STATUS": (False, 0x704)}) if "MCU_CONTROL" not in mali else None
ints = {"gpu": 0x020, "job": 0x1000, "mmu": 0x2000}
parts = {"rawstat": 0, "clear": 4, "mask": 8, "stat": 12}
for name, off, raw in regs(classes, "MaliCsf"):
    n = re.fullmatch(r"(\w+?)(?:_(lo|hi))?(\d*)", name)
    base, half, slot = n[1], n[2], n[3]
    extra = 4 if half == "hi" else 0
    if m := re.fullmatch(r"(gpu|job|mmu)_int_(\w+)", name):
        compare("MaliCsf", name, off, ints[m[1]] + parts[m[2]])
    elif name.startswith("doorbell"):
        compare("MaliCsf", name, off, 0x80000 + int(slot) * 0x10000)
    elif "{n}" in raw:
        spec = mali.get(base.upper())
        if spec and spec[0]: compare("MaliCsf", name, off, 0x2400 + 0x40 * int(slot) + spec[1] + extra)
        else: say("MaliCsf", name, "not in the spec's AS table")
    elif base.upper() in mali: compare("MaliCsf", name, off, mali[base.upper()][1] + extra)
    else: say("MaliCsf", name, "not in the spec's tables")

# Lines. SPI and GSIV differ by 32 and sit side by side in these tables, so a line
# has to be stated as an SPI in the spec for its instance, not just appear there.
def inst_rows():
    """(name, base, lines, source) with `for` loops expanded."""
    out, loop, cur = [], None, None
    for l in sky1.splitlines():
        f = l.split(" #")[0].split()
        if f[:1] == ["for"] and len(f) >= 4: loop = int(f[3].split("..")[1])
        elif f[:1] == ["instance"]: cur = {"name": f[1], "loop": loop}
        elif cur and f[:1] == ["regs"]: cur["regs"] = f[1]
        elif cur and f[:1] == ["lines"]: cur["lines"] = f[1:]
        elif cur and f[:1] == ["source"]: cur["source"] = f[2]
        elif f[:1] == ["}"]:
            if cur:
                for n in range(cur["loop"] or 1):
                    if "regs" in cur and cur.get("lines", ["none"])[0] not in ("none", "unknown"):
                        sub = lambda x: x.replace("{n}", str(n))
                        out.append((sub(cur["name"]), eval(sub(cur["regs"])), [eval(sub(x)) for x in cur["lines"]], cur["source"]))
                cur = None
            else: loop = None
    return out

# The devicetree (BSD-3-Clause) and its dual-licensed headers. Nothing else in
# ../linux is read, and sky1-power.h is GPL: its numbers come from sky1-soc/01.
DTSI = Path("../linux/arch/arm64/boot/dts/cix/sky1.dtsi").read_text()
assert DTSI.startswith("// SPDX-License-Identifier: BSD-3-Clause")
HEADERS = Path("../AbyssBSD/src/sys/contrib/device-tree/include/dt-bindings")
def node(base):
    m = re.search(rf"@{base:x}\s*\{{", DTSI)
    if not m: return None
    i, depth = m.end(), 1
    while depth:
        depth += (DTSI[i] == "{") - (DTSI[i] == "}")
        i += 1
    return DTSI[m.end():i]
def defines(path):
    text = (HEADERS / path).read_text()
    assert "BSD-2-Clause" in text.splitlines()[0], path
    return {m[1]: int(m[2], 0) for m in re.finditer(r"#define\s+(\w+)\s+(\w+)", text) if m[2][0].isdigit()}

lines_checked = 0
for name, base, nums, source in inst_rows():
    if source == "sky1.dtsi":
        said = [int(x) for x in re.findall(r"GIC_SPI (\d+)", node(base) or "")]
        lines_checked += len(nums)
        if said != nums:
            wrong += 1
            print(f"{name}: lines {nums}, and the devicetree says {said}")
        continue
    d, n_ = source.split("/")
    spec = next((SPECS / d).glob(n_ + "*")).read_text().splitlines()
    # A mailbox's registers start 0x80 in, and the spec gives the page.
    page = base & ~0xfff
    forms = [f"0x{b:08x}" for b in (base, page)] + [f"0x{b >> 16:04x}_{b & 0xffff:04x}" for b in (base, page)]
    stated = []
    for l in spec:
        cells = l.lower().split("|")
        for i, c in enumerate(cells):
            if not any(f in c for f in forms): continue
            # In the cell with the base, or the first number-only cell after it.
            if m := re.search(r"spi (\d+)", c): stated.append(int(m[1]))
            else:
                for later in cells[i + 1:]:
                    if m := re.fullmatch(r"\s*(\d+)(?:\s*/\s*\d+)?\s*", later):
                        stated.append(int(m[1]))
                        break
    for n in nums:
        lines_checked += 1
        if stated:
            if n not in stated:
                wrong += 1
                print(f"{name}: line {n}, and {source} says {stated}")
        # No row ties a number to this base, so it has to be called an SPI at least.
        elif not any(re.search(rf"SPI\W{{0,3}}{n}\b", l) or re.search(rf"SPI / .*\b[A-Z]+ {n} /", l) for l in spec):
            wrong += 1
            print(f"{name}: line {n} isn't an SPI in {source}")

# Supplies whose numbers come from those headers.
clocks, resets = defines("clock/cix,sky1.h"), defines("reset/cix,sky1-system-control.h")
supplies_checked = 0
for kind, n, table, macro, want in (
    [("uart_func", i, clocks, f"CLK_TREE_FCH_UART{i}_FUNC", "SCMI clock") for i in range(4)] +
    [("uart_apb", i, clocks, f"CLK_TREE_FCH_UART{i}_APB", "SCMI clock") for i in range(4)] +
    [("uart_func_rst", i, resets, f"SW_UART{i}_RST_FUNC_N", "FCH reset") for i in range(4)] +
    [("uart_apb_rst", i, resets, f"SW_UART{i}_RST_APB_N", "FCH reset") for i in range(4)] +
    [("i3c_func", i, clocks, f"CLK_TREE_FCH_I3C{i}_FUNC", "SCMI clock") for i in range(2)] +
    [("i3c_apb", i, clocks, f"CLK_TREE_FCH_I3C{i}_APB", "SCMI clock") for i in range(2)] +
    [("i3c_apb_rst", i, resets, f"SW_I3C{i}_RST_APB_N", "FCH reset") for i in range(2)]):
    m = re.search(rf"supply {kind}{{n}} .*note {want} (\d+)\+{{n}}", sky1)
    supplies_checked += 1
    if not m or int(m[1]) + n != table[macro]:
        wrong += 1
        print(f"{kind}{n}: the header says {macro} is {table[macro]}")

for i in range(2):
    for x, macro, off in (("g", f"SW_I3C{i}_RST_FUNC_G_N", 0), ("i", f"SW_I3C{i}_RST_FUNC_I_N", 1)):
        supplies_checked += 1
        if not re.search(rf"supply i3c_{x}_rst{{n}} .*note FCH reset {{n}}\*2" + ("\\+1" if off else "$"), sky1, re.M) or resets[macro] != i * 2 + off:
            wrong += 1
            print(f"i3c_{x}_rst{i}: the header says {macro} is {resets[macro]}")

print(f"{checked} registers, {lines_checked} lines and {supplies_checked} supplies compared with their sources, {wrong} wrong")
sys.exit(1 if wrong else 0)
