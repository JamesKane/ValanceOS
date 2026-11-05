#!/usr/bin/env python3
"""Boots the kernel on real firmware under QEMU, with hostile programs for domains,
and holds each to what must become of it. Run from the repository root.

Only lines the kernel wrote count: they start with QK- at the start of a line, and
everything a program prints is marked with its name."""
import os, re, shutil, subprocess, sys, tempfile
FIRMWARE = "/usr/share/edk2/aarch64/QEMU_EFI.fd"
sh = lambda c, **k: subprocess.run(c, shell=True, check=True, **k)
work = tempfile.mkdtemp()

# What each domain's end has to be, in the manifest's order.
WANT = [
    ("root", "exit=0x0"), ("bad_pointers", "exit=0x0"), ("unknown_call", "exit=0x7"),
    ("read_kernel", "killed=data at=0x48000000"), ("write_kernel", "killed=data at=0x48000000"), ("touch_uart", "killed=data at=0x9000000"),
    ("write_text", "killed=data"), ("write_rodata", "killed=data"), ("exec_data", "killed=instruction"), ("exec_stack", "killed=instruction"),
    ("privileged", "killed=illegal"), ("stack_overflow", "killed=data"), ("null_jump", "killed=instruction at=0x0"),
    ("spoof", "exit=0x0"), ("dirty_regs", "exit=0x0"), ("fresh_regs", "exit=0x0"), ("call_keeps_regs", "exit=0x0"), ("last", "exit=0x0"),
]

sh("cargo build -q -p vimage")
sh(f"rustc --edition 2024 -O -o {work}/machc tools/machc/machc.rs")
sh(f"{work}/machc machine {work}/gen")
env = dict(os.environ, QK_MANIFEST=f"{work}/gen/virt_manifest.rs")
sh("touch src/main.rs && cargo build -q --release", cwd="kernel/qk-arch-aarch64", env=env)
sh("cargo build -q --release --target aarch64-unknown-uefi", cwd="boot/loader")
LOADER = "boot/loader/target/aarch64-unknown-uefi/release/loader.efi"
KERNEL = "kernel/qk-arch-aarch64/target/aarch64-unknown-none/release/qk"

images = {"hello": "hello", "last": "last"}
images.update({n: n for n, _ in WANT if n not in ("root",)})
parts = []
for name in sorted(images):
    out = f"{work}/{name}"
    sh(f"""rustc --edition 2024 --target aarch64-unknown-none -C panic=abort -C opt-level=1 -C relocation-model=static --cfg 'probe="{name}"' \
           -C link-arg=--image-base=0x100000 -C link-arg=-zmax-page-size=4096 -C link-arg=-zseparate-loadable-segments -C link-arg=--entry=_start \
           -A warnings -o {out} user/probe/probe.rs""")
    parts.append(f"{name}={out}:16384")

esp = work + "/esp"
os.makedirs(esp + "/EFI/BOOT"); os.makedirs(esp + "/valance")
shutil.copy(LOADER, esp + "/EFI/BOOT/BOOTAA64.EFI")
sh(f"target/debug/vimage virt {esp}/valance/boot.img kernel={KERNEL}:65536 {' '.join(parts)}")

wrong = 0
def boot(name, cpu, el2):
    global wrong
    out = f"{work}/{name}.serial"
    m = "virt,virtualization=on" if el2 else "virt"
    c = ["qemu-system-aarch64", "-machine", m, "-cpu", cpu, "-m", "512M", "-bios", FIRMWARE, "-display", "none", "-monitor", "none", "-serial", f"file:{out}",
         "-no-reboot", "-drive", f"if=none,id=d,format=raw,readonly=on,file=fat:{esp}", "-device", "virtio-blk-pci,drive=d", "-device", "virtio-rng-pci"]
    try: subprocess.run(c, timeout=120, capture_output=True)
    except subprocess.TimeoutExpired: pass
    text = open(out, errors="replace").read()
    lines = [l.strip() for l in text.splitlines()]
    mine = [l for l in lines if l.startswith("QK-")]
    problems = []
    if not any(l.startswith("QK-BOOT") for l in mine): problems.append("no QK-BOOT")
    if any(l.startswith("QK-PANIC") for l in mine): problems.append([l for l in mine if "PANIC" in l][0])
    domains = [l for l in mine if l.startswith("QK-DOMAIN")]
    for i, (d, want) in enumerate(WANT):
        got = domains[i] if i < len(domains) else "(nothing)"
        if not got.startswith(f"QK-DOMAIN {d} ") or want not in got: problems.append(f"{d}: wanted {want}, got {got}")
    if len(domains) != len(WANT): problems.append(f"{len(domains)} domains ended, not {len(WANT)}")
    if "QK-DONE intact=0x1" not in mine: problems.append("no QK-DONE intact=0x1")
    if "[root] hello from EL0" not in lines: problems.append("root said nothing")
    if not any(l.startswith("[spoof] ") for l in lines): problems.append("the spoof wasn't marked")
    if any(l.startswith("[read_kernel]") for l in lines): problems.append("read_kernel got as far as printing")
    if any("exit=0x63" in l for l in mine): problems.append("an attack worked")
    # Writable data, and not the read-only page the compiler would like it to be.
    data = re.search(r"exec_data killed=instruction at=(0x\w+)", text)
    rodata = re.search(r"write_rodata killed=data at=(0x\w+)", text)
    if data and rodata and data[1] == rodata[1]: problems.append("exec_data ran from read-only data")
    if problems:
        wrong += 1
        print(f"{name}: WRONG")
        for p in problems[:8]: print("    " + p[:120])
        print("    ...", *text.strip().splitlines()[-3:], sep="\n    ")
        # For mutants: one failure is the answer, and each boot takes a while.
        if os.environ.get("STOP"): sys.exit(1)
    else:
        print(f"{name}: ok, {len(domains)} domains")
    return mine

first = boot("EL1", "max", False)
for l in first: print("   ", l[:100])
boot("EL2 with VHE", "max", True)
boot("EL2 without VHE", "cortex-a57", True)
shutil.rmtree(work)
print("wrong:", wrong)
sys.exit(wrong)
