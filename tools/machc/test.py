#!/usr/bin/env python3
"""machc's own controls. Each file in machine/bad has lines ending `# @bad` or
`# @ok`, as the compile-fail cases do. The control must pass every check, and
the bad variant must fail with the error named on its `# expect:` line."""
import subprocess, sys, tempfile
from pathlib import Path
ROOT = Path(__file__).resolve().parents[2]
with tempfile.TemporaryDirectory() as t:
    d = Path(t)
    subprocess.run(["gcc", "-std=c23", "-O2", "-Wall", "-Wextra", "-Werror", "-Wswitch-enum", "-o", d / "machc", ROOT / "tools/machc/machc.c"], check=True)
    wrong = 0
    def variant(text, drop):
        return "\n".join(l for l in text.splitlines() if not l.rstrip().endswith(drop)) + "\n"
    def run(src):
        (d / "t.mach").write_text(src)
        p = subprocess.run([d / "machc", "--check", d / "t.mach", ROOT / "machine"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        return p.returncode, p.stdout
    files = sorted((ROOT / "machine/bad").glob("*.mach"))
    for f in files:
        text = f.read_text()
        want = next(l.split("expect:")[1].strip() for l in text.splitlines() if "expect:" in l)
        ok_rc, ok_out = run(variant(text, "@bad"))
        bad_rc, bad_out = run(variant(text, "@ok"))
        r = "rejected" if ok_rc == 0 and bad_rc == 1 and want in bad_out else "WRONG"
        if r != "rejected":
            wrong += 1
            print(f"{f.stem}: control rc={ok_rc} {ok_out[:90]!r} / bad rc={bad_rc} {bad_out[:90]!r}")
    print(f"{len(files) - wrong} of {len(files)} descriptions rejected for the right reason")
    # Descriptions that aren't well formed at all: machc must stop (rc 2) and say why,
    # and must not read past the words that are there. And sound ones it once choked on.
    def check(f):
        p = subprocess.run([d / "machc", "--check", f, ROOT / "machine"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        return p.returncode, p.stdout
    malformed = sorted((ROOT / "machine/malformed").glob("*.mach"))
    for f in malformed:
        want = f.read_text().splitlines()[0].split("expect:")[1].strip()
        rc, out = check(f)
        if rc != 2 or want not in out:
            wrong += 1
            print(f"{f.stem}: rc={rc} {out[:120]!r}, wanted rc=2 and {want!r}")
    sound = sorted((ROOT / "machine/sound").glob("*.mach"))
    for f in sound:
        rc, out = check(f)
        if rc != 0:
            wrong += 1
            print(f"{f.stem}: rc={rc} {out[:120]!r}, wanted rc=0")
    # Known chip whose isa disagrees with runtime/manifest/chips.h must be rejected.
    bad_isa = (ROOT / "machine/virt.mach").read_text().replace("isa aarch64", "isa riscv64", 1)
    rc, out = run(bad_isa)
    if rc != 1 or "does not match chips.h" not in out:
        wrong += 1
        print(f"virt-bad-isa: rc={rc} {out[:120]!r}, wanted rc=1 and chips.h mismatch")
    print(f"{len(malformed)} malformed and {len(sound)} sound descriptions checked")
sys.exit(wrong)
