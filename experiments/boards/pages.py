#!/usr/bin/env python3
"""Which blocks share a 4 KiB page? The MMU can't separate them, so they need one
owner, or a mediator, or the language. Reads the K3 manual's address map, which
stays where it is: this prints facts computed from it.

Usage: pages.py [path to 06_address_map.md]
"""
import re, sys
from collections import defaultdict
from pathlib import Path
DEF = Path(__file__).resolve().parents[3] / "spacemit-docs-chip/en/key_stone/k3/k3_docs/k3_usermanual/06_address_map.md"
text = Path(sys.argv[1] if len(sys.argv) > 1 else DEF).read_text()
main = text.split("## 6.2")[0]
blocks = []
for line in main.splitlines():
    c = [x.strip() for x in line.split("|")]
    if len(c) < 4 or not c[2].startswith("0x"): continue
    name = re.sub(r"\s*\(.*?\)\s*$", "", c[1])
    if name.lower().startswith("reserved"): continue
    base, size = (int(x.replace("_", ""), 16) for x in c[2:4])
    blocks.append((base, size, name))
pages = defaultdict(list)
for b, s, n in blocks:
    for p in range(b >> 12, (b + s - 1 >> 12) + 1):
        pages[p].append((b, s, n))
shared = {p: v for p, v in sorted(pages.items()) if len(v) > 1}
print(f"{len(blocks)} named blocks, {len(shared)} pages hold more than one")
sub = [x for x in blocks if x[1] < 4096]
print(f"{len(sub)} blocks are smaller than a page")
for p, v in shared.items():
    print(f"  {p << 12:#011x}: " + ", ".join(f"{n} (+{b & 0xfff:#x})" for b, s, n in v))
