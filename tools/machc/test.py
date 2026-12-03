#!/usr/bin/env python3
"""machc's own controls. Each file in machine/bad has lines ending `# @bad` or
`# @ok`, as the compile-fail cases do. The control must pass every check, and
the bad variant must fail with the error named on its `# expect:` line."""
import re, shutil, subprocess, sys, tempfile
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
    # A known chip whose isa disagrees with runtime/manifest/chips.h must be rejected.
    virt = (ROOT / "machine/virt.mach").read_text()
    def edited(pattern, repl):
        out, n = re.subn(pattern, repl, virt, count=1, flags=re.M)
        if n != 1: sys.exit(f"machine/virt.mach has no line matching {pattern!r}; fix this test")
        return out
    bad_isa = edited(r"^(\s*)isa\s+aarch64\b", r"\1isa riscv64")
    bad_name = edited(r"^machine\s+virt\b", "machine virt2")
    rc, out = run(bad_isa)
    if rc != 1 or "isa 'riscv64' does not match chips.h ('aarch64')" not in out:
        wrong += 1
        print(f"virt-bad-isa: rc={rc} {out[:120]!r}, wanted rc=1 and the chips.h isa mismatch")
    # The generate path: a chip that fails must get no manifest, not even a stale one
    # from an earlier run, while the other chips still get theirs. Both a wrong isa and
    # a machine name that doesn't match the file's chip have to fail.
    def generate(name, virt_text, want):
        global wrong
        src, gen = d / name / "machine", d / name / "gen"
        shutil.copytree(ROOT / "machine", src)
        (src / "virt.mach").write_text(virt_text)
        gen.mkdir()
        (gen / "virt_manifest.c").write_text("stale\n")
        p = subprocess.run([d / "machc", src, gen], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        problems = []
        if want is None:
            if p.returncode != 0: problems.append(f"rc={p.returncode}, wanted 0")
            if not (gen / "virt_manifest.c").exists() or (gen / "virt_manifest.c").read_text() == "stale\n":
                problems.append("virt_manifest.c was not written")
        else:
            if p.returncode != 1: problems.append(f"rc={p.returncode}, wanted 1")
            if want not in p.stdout: problems.append(f"no {want!r}")
            if (gen / "virt_manifest.c").exists(): problems.append("virt_manifest.c was left behind")
        if not (gen / "virt_rv64_manifest.c").exists(): problems.append("virt_rv64_manifest.c is missing")
        if problems:
            wrong += 1
            print(f"{name}: {'; '.join(problems)} / {p.stdout[:160]!r}")
    generate("gen-ok", virt, None)
    generate("gen-bad-isa", bad_isa, "virt: isa 'riscv64' does not match chips.h ('aarch64')")
    generate("gen-bad-name", bad_name, "virt: machine 'virt2' does not match chips.h ('virt')")
    print(f"{len(malformed)} malformed and {len(sound)} sound descriptions checked")
sys.exit(wrong)
