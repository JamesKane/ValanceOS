#!/usr/bin/env python3
"""Boots the kernel on real firmware under QEMU, with hostile programs for domains,
and holds each to what must become of it. Run from the repository root.

Only lines the kernel wrote count: they start with QK- at the start of a line, and
everything a program prints is marked with its name."""
import argparse, os, re, shutil, subprocess, sys, tempfile
ap = argparse.ArgumentParser()
ap.add_argument("--arch", choices=("aarch64", "riscv64"), default="aarch64")
ARCH = ap.parse_args().arch
sh = lambda c, **k: subprocess.run(c, shell=True, check=True, **k)
work = tempfile.mkdtemp()

# What must become of each domain, in the manifest's order. They share the CPU now, so
# the order they end in is not this one.
if ARCH == "aarch64":
    FIRMWARE = "/usr/share/edk2/aarch64/QEMU_EFI.fd"
    WANT = [
        ("root", "exit=0x0"), ("bad_pointers", "exit=0x0"), ("unknown_call", "exit=0x7"),
        ("read_kernel", "killed=data at=0x48000000"), ("write_kernel", "killed=data at=0x48000000"), ("touch_uart", "killed=data at=0x9000000"),
        ("write_text", "killed=data"), ("write_rodata", "killed=data"), ("exec_data", "killed=instruction"), ("exec_stack", "killed=instruction"),
        ("privileged", "killed=illegal"), ("stack_overflow", "killed=data"), ("null_jump", "killed=instruction at=0x0"),
        ("spoof", "exit=0x0"), ("dirty_regs", "exit=0x0"), ("spin", "killed=parent"), ("fresh_regs", "exit=0x0"), ("call_keeps_regs", "exit=0x0"),
        ("mask_irq", "killed=illegal"), ("timer_off", "killed=illegal"), ("gic_off", "killed=illegal"),
        ("touch_gicd", "killed=data at=0x8000000"), ("touch_gicr", "killed=data at=0x80a0000"), ("wait_forever", "killed=other"),
        ("kill_parent", "exit=0x0"), ("call_spin", "killed=parent"), ("regs_a", "exit=0x0"), ("regs_b", "exit=0x0"),
        ("ipc_server", "exit=0x0"), ("ipc_client", "exit=0x0"), ("last", "exit=0x0"),
    ]
    sh("make -s vimage loader qk-debug qk")
    PROBE_FLAGS = "--target=aarch64-none-elf -std=c23 -ffreestanding -fno-stack-protector -fno-pic -fno-pie -O1 -Wall -Wextra -Werror"
    CHIP = "virt"
    LOADER = "build/boot/loader.efi"
    EFI_NAME = "BOOTAA64.EFI"
    KERNEL = "build/kernel/qk-debug"
    RELEASE = "build/kernel/qk"
else:
    FIRMWARE = "/usr/share/edk2/riscv/RISCV_VIRT_CODE.qcow2"
    VARS = "/usr/share/edk2/riscv/RISCV_VIRT_VARS.qcow2"
    WANT = [
        ("root", "exit=0x0"), ("bad_pointers", "exit=0x0"), ("unknown_call", "exit=0x7"),
        ("read_kernel", "killed=data at=0x88000000"), ("write_kernel", "killed=data at=0x88000000"), ("touch_uart", "killed=data at=0x10000000"),
        ("write_text", "killed=data"), ("write_rodata", "killed=data"), ("exec_data", "killed=instruction"), ("exec_stack", "killed=instruction"),
        ("privileged", "killed=illegal"), ("stack_overflow", "killed=data"), ("null_jump", "killed=instruction at=0x0"),
        ("spoof", "exit=0x0"), ("dirty_regs", "exit=0x0"), ("spin", "killed=parent"), ("fresh_regs", "exit=0x0"), ("call_keeps_regs", "exit=0x0"),
        ("mask_irq", "killed=illegal"), ("timer_off", "killed=illegal"),
        ("touch_plic", "killed=data at=0xc000000"), ("touch_clint", "killed=data at=0x2000000"),
        ("kill_parent", "exit=0x0"), ("call_spin", "killed=parent"), ("regs_a", "exit=0x0"), ("regs_b", "exit=0x0"),
        ("ipc_server", "exit=0x0"), ("ipc_client", "exit=0x0"), ("last", "exit=0x0"),
    ]
    sh("make -s vimage loader-rv64 qk-rv64-debug qk-rv64")
    PROBE_FLAGS = "--target=riscv64-none-elf -march=rv64gc -mabi=lp64d -mcmodel=medany -std=c23 -ffreestanding -fno-stack-protector -fno-pic -fno-pie -O1 -Wall -Wextra -Werror"
    CHIP = "virt_rv64"
    LOADER = "build/boot/loader-rv64.efi"
    EFI_NAME = "BOOTRISCV64.EFI"
    KERNEL = "build/kernel/qk-rv64-debug"
    RELEASE = "build/kernel/qk-rv64"

STOPPED = 10

images = {"hello": "hello"}
images.update({n: n for n, _ in WANT if n not in ("root",)})
parts = []
for name in sorted(images):
    obj = f"{work}/{name}.o"
    out = f"{work}/{name}"
    sh(f"clang {PROBE_FLAGS} -DPROBE_{name} -c user/probe/probe.c -o {obj}")
    sh(f"ld.lld -nostdlib -static --image-base=0x100000 -z max-page-size=4096 "
       f"-z separate-loadable-segments --entry=_start {obj} -o {out}")
    parts.append(f"{name}={out}:16384")

esp = work + "/esp"
os.makedirs(esp + "/EFI/BOOT"); os.makedirs(esp + "/valance")
shutil.copy(LOADER, esp + "/EFI/BOOT/" + EFI_NAME)
sh(f"build/vimage {CHIP} {esp}/valance/boot.img kernel={KERNEL}:65536 {' '.join(parts)}")

# How a panicking debug kernel ends QEMU on AArch64 (qk-debug). Only the kernel can
# use it: userspace=off leaves the call undefined at EL0.
SEMIHOSTING = ["-semihosting-config", "enable=on,target=native,userspace=off"]

wrong = 0
# Runs QEMU on a boot disk. Returns what came out of the serial port, and QEMU's exit
# status, or None if it had to be stopped.
def qemu(name, disk, cpu, el2):
    out = f"{work}/{name}.serial"
    if ARCH == "aarch64":
        m = "virt,gic-version=3" + (",virtualization=on" if el2 else "")
        c = ["qemu-system-aarch64", "-machine", m, "-cpu", cpu, "-m", "512M", *SEMIHOSTING, "-bios", FIRMWARE, "-display", "none", "-monitor", "none", "-serial", f"file:{out}",
             "-no-reboot", "-drive", f"if=none,id=d,format=raw,readonly=on,file=fat:{disk}", "-device", "virtio-blk-pci,drive=d", "-device", "virtio-rng-pci"]
    else:
        vcopy = f"{work}/{name}.vars.qcow2"
        shutil.copy(VARS, vcopy)
        c = ["qemu-system-riscv64", "-machine", "virt", "-m", "512M",
             "-drive", f"if=pflash,format=qcow2,unit=0,readonly=on,file={FIRMWARE}",
             "-drive", f"if=pflash,format=qcow2,unit=1,file={vcopy}",
             "-display", "none", "-monitor", "none", "-serial", f"file:{out}",
             "-no-reboot", "-drive", f"if=none,id=d,format=raw,readonly=on,file=fat:{disk}", "-device", "virtio-blk-pci,drive=d", "-device", "virtio-rng-pci"]
    try: status = subprocess.run(c, timeout=90, capture_output=True).returncode
    except subprocess.TimeoutExpired: status = None
    return open(out, errors="replace").read(), status

# What ships refuses the debug call, so there bad_pointers can't print what is its own.
RELEASE_WANT = {"bad_pointers": "exit=0x2"}

# The debug kernel on the bundle in esp, or with release the kernel that ships on its
# own. That one prints nothing for a program, doesn't recheck the bundle, and won't
# say how often it stopped anybody, so it's held to what became of each domain.
def boot(name, cpu, el2, release=False):
    global wrong
    disk = esp
    if release:
        disk = f"{work}/release"
        shutil.copytree(esp, disk)
        sh(f"build/vimage {CHIP} {disk}/valance/boot.img kernel={RELEASE}:65536 {' '.join(parts)}")
    text, status = qemu(name, disk, cpu, el2)
    lines = [l.strip() for l in text.splitlines()]
    mine = [l for l in lines if l.startswith("QK-")]
    problems = []
    if not any(l.startswith("QK-BOOT") for l in mine): problems.append("no QK-BOOT")
    if status != 0: problems.append(f"QEMU {'never stopped' if status is None else f'exited {status}'}, not 0")
    if any(l.startswith("QK-PANIC") for l in mine): problems.append([l for l in mine if "PANIC" in l][0])
    ended = {l.split()[1]: l for l in mine if l.startswith("QK-DOMAIN")}
    domains = [l for l in mine if l.startswith("QK-DOMAIN")]
    for d, want in WANT:
        if release: want = RELEASE_WANT.get(d, want)
        got = ended.get(d, "(nothing)")
        if want not in got: problems.append(f"{d}: wanted {want}, got {got}")
    if len(domains) != len(WANT): problems.append(f"{len(domains)} domains reported, not {len(WANT)}")
    if not release:
        # A hundredth of a second each, and the same number of them for all who never end.
        slices = lambda d: int(re.search(r"slices=(0x\w+)", ended.get(d, "slices=0x0"))[1], 16)
        used = lambda d: int(re.search(r"used=(0x\w+)", ended.get(d, "used=0x0"))[1], 16)
        boot_line = next((l for l in mine if l.startswith("QK-BOOT")), "")
        slice = re.search(r"slice=(0x\w+)", boot_line)
        for d in ("regs_a", "regs_b"):
            if slices(d) < STOPPED: problems.append(f"{d} ended after {slices(d)} slices, so it wasn't stopped {STOPPED} times")
        for a, b in (("spin", "call_spin"), ("root", "spin"), ("root", "call_spin")):
            if abs(slices(a) - slices(b)) > 1: problems.append(f"unfair: {a} had {slices(a)} slices and {b} had {slices(b)}")
        for d in ("spin", "call_spin"):
            if slice and used(d) < slices(d) * int(slice[1], 16): problems.append(f"{d} was stopped early: {used(d)} ticks in {slices(d)} slices")
        if slices("spin") < STOPPED: problems.append(f"spin only ran {slices('spin')} slices")
    done_line = next((l for l in mine if l.startswith("QK-DONE")), "")
    if not done_line: problems.append("no QK-DONE")
    if not release and "intact=0x1" not in done_line: problems.append("no QK-DONE intact=0x1")
    recl = re.search(r"reclaimed=(0x\w+)", done_line)
    if not recl or int(recl[1], 16) < 200: problems.append(f"memory not reclaimed: {done_line}")
    if release:
        if any(re.match(r"\[[a-z_]+\] ", l) for l in lines):
            problems.append("the release kernel printed for a program")
    else:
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

# Everything needs a GICv3, and a machine without one has to be told so, not hang.
def refused():
    global wrong
    out = f"{work}/gicv2.serial"
    c = ["qemu-system-aarch64", "-machine", "virt,gic-version=2", "-cpu", "cortex-a57", "-m", "512M", *SEMIHOSTING, "-bios", FIRMWARE, "-display", "none", "-monitor", "none", "-serial", f"file:{out}",
         "-no-reboot", "-drive", f"if=none,id=d,format=raw,readonly=on,file=fat:{esp}", "-device", "virtio-blk-pci,drive=d", "-device", "virtio-rng-pci"]
    try: status = subprocess.run(c, timeout=60, capture_output=True).returncode
    except subprocess.TimeoutExpired: status = None
    text = open(out, errors="replace").read()
    if "QK-PANIC no GICv3" in text and status == 3: print("GICv2: ok, refused")
    else:
        wrong += 1
        print(f"GICv2: WRONG, QEMU status {status}", *text.strip().splitlines()[-3:], sep="\n    ")

# A kernel that panics has to say so to the host too, in QEMU's exit status. Only the
# debug build can (QK_DEBUG). One bundle makes it die before its own tables are on
# and the other after: on rv64 the device it writes is at another address by then.
def panics(name, bundle, why, cpu="max", el2=False):
    global wrong
    disk = f"{work}/{name}"
    shutil.copytree(esp, disk)
    sh(f"build/vimage {CHIP} {disk}/valance/boot.img kernel={KERNEL}:65536 {' '.join(bundle)}")
    text, status = qemu(name, disk, cpu, el2)
    if f"QK-PANIC {why}" in [l.strip() for l in text.splitlines()] and status == 3:
        print(f"{name}: ok, panicked and QEMU exited 3")
    else:
        wrong += 1
        print(f"{name}: WRONG, QEMU status {status}, wanted 3 and QK-PANIC {why}", *text.strip().splitlines()[-3:], sep="\n    ")

if ARCH == "aarch64":
    first = boot("EL1", "max", False)
    for l in first: print("   ", l[:100])
    boot("EL2 with VHE", "max", True)
    boot("EL2 without VHE", "cortex-a57", True)
    boot("release at EL1", "max", False, release=True)
    refused()
else:
    first = boot("S-mode", "", False)
    for l in first: print("   ", l[:100])
    boot("release in S-mode", "", False, release=True)
panics("panic_before_paging", [p for p in parts if not p.startswith("hello=")], "the bundle lacks an image")
too_big = [p.rsplit(":", 1)[0] + ":536870912" if p.startswith("hello=") else p for p in parts]
panics("panic_after_paging", too_big, "a program won't load")
if ARCH == "aarch64":
    # The kernel is handed a different level, and powers off another way, from EL2.
    panics("panic_at_EL2_with_VHE", too_big, "a program won't load", "max", True)
    panics("panic_at_EL2_without_VHE", too_big, "a program won't load", "cortex-a57", True)
shutil.rmtree(work)
print("wrong:", wrong)
sys.exit(wrong)
