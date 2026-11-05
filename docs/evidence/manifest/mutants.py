#!/usr/bin/env python3
"""Each break of the manifest must be caught. Run from the repository root.
`spec` is docs/evidence/classes/check.py, `test` is manifest-check's tests."""
import subprocess, sys
S, T = "machine/sky1.mach", "tools/machc/machc.rs"
SPEC = "python3 -I docs/evidence/classes/check.py"
TEST = "timeout 120 cargo test -q -p manifest-check"
M = [
    ("I2C lines as GSIV", S, "lines 286+{n}", "lines 318+{n}", SPEC),
    ("the VPU's line as GSIV", S, "lines 326", "lines 358", SPEC),
    ("a DPU line stride", S, "lines 316+{n}*2", "lines 316+{n}", SPEC),
    ("sensor mailbox lines swapped", S, "lines 391", "lines 390x", SPEC),
    ("PM mailbox lines swapped", S, "lines 363", "lines 359x", SPEC),
    ("the AEU's stream given to a DPU", S, "{n}*6+3 ", "{n}*6+2 ", TEST),
    ("the NPU's stream", S, "streams 0x1e", "streams 0x1d", TEST),
    ("a duplicate line", S, "lines 294+{n}", "lines 326", TEST),
    ("a UART line off by one", S, "lines 296+{n}", "lines 297+{n}", SPEC),
    ("a UART clock from the wrong table", S, "note SCMI clock 263+{n}", "note SCMI clock 262+{n}", SPEC),
    ("an I3C reset misnumbered", S, "note FCH reset 9+{n}", "note FCH reset 8+{n}", SPEC),
    ("a PCIe line wrong", S, "lines 445 446 447 448", "lines 445 446 447 449", SPEC),
    ("slots drift from the code", T, 'dom(&d.head[1]), g.slot);', 'dom(&d.head[1]), g.slot + 1);', TEST),
    ("confined from nothing", T, "opt(i.via.as_deref().map(|v| inst(v))), i.translator, c.confined(i));", "opt(i.via.as_deref().map(|v| inst(v))), i.translator, true);", TEST),
    ("children before parents", T, "    let order = domain_order(c);\n    let dom = |n: &str|", "    let mut order = domain_order(c);\n    order.reverse();\n    let dom = |n: &str|", TEST),
    ("a port on the wrong instance", T, 'GrantIs::Port(t) => format!("What::Port({})", by_ty(t)),', 'GrantIs::Port(t) => format!("What::Port({})", by_ty(t) + 1),', TEST),
    ("a child held by nobody", T, 'GrantIs::Child(k) => format!("What::Child({})", dom(k)),', 'GrantIs::Child(_) => format!("What::Child(0)"),', TEST),
]
bad = 0
for name, path, a, b, cmd in M:
    keep = open(path).read()
    assert keep.count(a) >= 1, name
    # `lines 390x` means: swap this line with its partner.
    if b.endswith("x"):
        x, y = a, b[:-1]
        new = keep.replace(x, "@@").replace(y, x).replace("@@", y)
    else:
        new = keep.replace(a, b)
    open(path, "w").write(new)
    try: r = subprocess.run(cmd, shell=True, capture_output=True, text=True)
    finally: open(path, "w").write(keep)
    out = r.stdout + r.stderr
    why = [l.strip() for l in out.splitlines() if " says " in l or "Err(" in l or "panicked" in l or "left:" in l or "refused" in l or l.startswith("sky1:")]
    if r.returncode == 0: bad += 1
    print(f"{name:34} {'caught' if r.returncode else 'NOT CAUGHT':11}{(why[0] if why else '')[:72]}")
print("uncaught:", bad)
sys.exit(bad)
