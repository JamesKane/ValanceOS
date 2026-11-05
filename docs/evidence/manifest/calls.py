#!/usr/bin/env python3
"""Breaks to the endpoint rules, in the description and in validate. Each must be
caught. Run from the repository root."""
import subprocess, sys
S, V, T = "machine/sky1.mach", "runtime/manifest/src/lib.rs", "tools/machc/machc.rs"
TEST = "timeout 120 cargo test -q -p manifest-check"
M = [
    ("the Acpi server removed", S, "    acpi server Acpi\n", ""),
    ("the supply server serves itself", S, "    acpi endpoint Acpi\n", "    acpi endpoint Acpi\n    self server Acpi\n"),
    ("the wrong firmware function", S, "firmware trap 0xc2000001", "firmware trap 0xc2000002"),
    ("validate: no server allowed", V, "let Some(server) = servers.next() else { return Err(Bad::NoServer(i)) };", "let Some(server) = servers.next() else { continue };"),
    ("validate: two servers allowed", V, "if servers.next().is_some() { return Err(Bad::TwoServers(i)) }\n", ""),
    ("validate: self-calls allowed", V, "if c.domain == server.domain { return Err(Bad::CallsItself(i)) }\n", ""),
    ("validate: no client allowed", V, "if clients == 0 { return Err(Bad::NoClient(i)) }\n", ""),
    ("validate: cycles allowed", V, "if r & (1 << d) != 0 { return Err(Bad::CallCycle(d)) }", "let _ = (d, r);"),
    ("validate: direct calls only", V, "if *r & (1 << k) != 0 { *r |= via }", "let _ = via; let _ = r;"),
    ("validate: trap function 0", V, "function == 0 || ", ""),
    ("validate: a trap held twice", V, " || g[..i].iter().any(|y| y.what == x.what)", ""),
    ("server slot written as client", T, 'GrantIs::Server(p) => format!("What::Server({})", ep(p)),', 'GrantIs::Server(p) => format!("What::Client({})", ep(p)),'),
]
bad = 0
for name, path, a, b in M:
    keep = open(path).read()
    assert keep.count(a) == 1, name
    open(path, "w").write(keep.replace(a, b))
    try: r = subprocess.run(TEST, shell=True, capture_output=True, text=True)
    finally: open(path, "w").write(keep)
    if r.returncode == 0: bad += 1
    why = [l.strip() for l in (r.stdout + r.stderr).splitlines() if l.startswith("sky1:") or "panicked" in l]
    print(f"{name:34} {'caught' if r.returncode else 'NOT CAUGHT':11}{(why[0] if why else '')[:70]}", flush=True)
print("uncaught:", bad)
sys.exit(bad)
