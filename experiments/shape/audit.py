#!/usr/bin/env python3
"""Lists every safe `pub fn` in qos.rs that takes a number and reaches memory.

The compiler can't see this kind of hole: the function is safe, so a `forbid`
crate may call it, and the `unsafe` is inside it. Each one has to be listed
below with what bounds its number, so a new one fails until someone has looked.
"""
import re, sys
from pathlib import Path
CHECKED = {
    "Buffer::fill": "word < words", "Buffer::peek": "word < words",
    "SharedBuf::load": "word < words", "SharedBuf::store": "word < words",
    "ReadMap::load32": "word < words", "ReadMap::load64": "even, word + 1 < words, no wrap",
    "Ring::take": "i % cap", "Canvas::store": "word < words",
}
src = Path(__file__).with_name("qos.rs").read_text()
found, impl = [], "?"
lines = src.splitlines()
for i, l in enumerate(lines):
    m = re.match(r"impl(?:<[^{]*?>)?\s+(?:[\w:<>'&, ]+ for )?(\w+)", l)
    if m: impl = m.group(1)
    m = re.match(r"\s+pub fn (\w+)(?:<[^(]*>)?\(([^)]*)\)", l)
    if not m or not re.search(r":\s*(usize|u32|u64)\b", m.group(2)): continue
    body = []
    for b in lines[i:]:
        body.append(b)
        if b.startswith("    }"): break
    text = "\n".join(body)
    if "unsafe" in text and re.search(r"as \*(const|mut)|hw::(read|write|load)", text):
        found.append(f"{impl}::{m.group(1)}")
bad = [f for f in found if f not in CHECKED]
gone = [c for c in CHECKED if c not in found]
print(f"{len(found)} safe functions take a number and reach memory; {len(found) - len(bad)} are listed")
for f in bad: print("NOT LISTED", f)
for c in gone: print("STALE", c)
sys.exit(bool(bad or gone))
