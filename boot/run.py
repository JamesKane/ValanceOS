#!/usr/bin/env python3
"""Boots the real firmware under QEMU, through the real loader, into a kernel that
checks what it was promised. Run from the repository root.

QEMU's emulation has no caches, so a pass here says nothing about cache cleaning."""
import argparse, os, re, shutil, subprocess, sys, tempfile
ROOT = os.getcwd()
ap = argparse.ArgumentParser()
ap.add_argument("--arch", choices=("aarch64", "riscv64"), default="aarch64")
ARCH = ap.parse_args().arch
sh = lambda c, **k: subprocess.run(c, shell=True, check=True, **k)
if ARCH == "aarch64":
    FIRMWARE = "/usr/share/edk2/aarch64/QEMU_EFI.fd"
    sh("make -s vimage loader testkernel")
    LOADER = "build/boot/loader.efi"
    EFI_NAME = "BOOTAA64.EFI"
    KERNEL = "build/boot/testkernel"
    CHIP = "virt"
else:
    FIRMWARE = "/usr/share/edk2/riscv/RISCV_VIRT_CODE.qcow2"
    VARS = "/usr/share/edk2/riscv/RISCV_VIRT_VARS.qcow2"
    sh("make -s vimage loader-rv64 testkernel-rv64")
    LOADER = "build/boot/loader-rv64.efi"
    EFI_NAME = "BOOTRISCV64.EFI"
    KERNEL = "build/boot/testkernel-rv64"
    CHIP = "virt_rv64"
VIMAGE = "build/vimage"
work = tempfile.mkdtemp()

def esp(name, make):
    d = os.path.join(work, name)
    os.makedirs(d + "/EFI/BOOT"); os.makedirs(d + "/valance")
    shutil.copy(LOADER, d + "/EFI/BOOT/" + EFI_NAME)
    make(d + "/valance/boot.img")
    return d
def good(p): sh(f"{VIMAGE} {CHIP} {p} kernel={KERNEL}:65536")
def boot(d, cpu="max", el2=False, rng=True, timeout=120):
    out = d + ".serial"
    if ARCH == "aarch64":
        m = "virt,virtualization=on" if el2 else "virt"
        c = ["qemu-system-aarch64", "-machine", m, "-cpu", cpu, "-m", "512M", "-bios", FIRMWARE, "-display", "none", "-monitor", "none",
             "-serial", f"file:{out}", "-no-reboot", "-drive", f"if=none,id=d,format=raw,readonly=on,file=fat:{d}", "-device", "virtio-blk-pci,drive=d"]
    else:
        vcopy = d + ".vars.qcow2"
        shutil.copy(VARS, vcopy)
        c = ["qemu-system-riscv64", "-machine", "virt", "-m", "512M",
             "-drive", f"if=pflash,format=qcow2,unit=0,readonly=on,file={FIRMWARE}",
             "-drive", f"if=pflash,format=qcow2,unit=1,file={vcopy}",
             "-display", "none", "-monitor", "none", "-serial", f"file:{out}", "-no-reboot",
             "-drive", f"if=none,id=d,format=raw,readonly=on,file=fat:{d}", "-device", "virtio-blk-pci,drive=d"]
    if rng: c += ["-device", "virtio-rng-pci"]
    try: subprocess.run(c, timeout=timeout, capture_output=True)
    except subprocess.TimeoutExpired: pass
    return open(out, errors="replace").read()

wrong = 0
def check(name, ok, text):
    global wrong
    if not ok:
        wrong += 1
        print(f"{name}: WRONG\n    " + "\n    ".join(text.strip().splitlines()[-6:]))
        # For mutants: one failure is the answer, and each boot takes a while.
        if os.environ.get("STOP"): sys.exit(1)
    else: print(f"{name}: ok")
def fields(t):
    m = re.search(r"VALANCE-KERNEL(.*?)\r?\nVALANCE-OK", t, re.S)
    return dict(x.split("=") for x in m[1].split()) if m else None
def passed(t, **want):
    f = fields(t)
    return f is not None and "VALANCE-FAIL" not in t and all(f.get(k) == v for k, v in want.items())

d = esp("good", good)
one = boot(d)
if ARCH == "aarch64":
    check("EL1, firmware RNG and RNDR", passed(one, el="0x1", strong="0x1", entropy="0x3"), one)
else:
    check("S-mode, firmware RNG", passed(one, el="0x1", strong="0x1", entropy="0x1"), one)
check("firmware's runtime memory is kept", bool(fields(one)) and int(fields(one)["runtime"], 16) > 0, one)
f1 = fields(one)
if f1: print("   ", {k: v for k, v in f1.items() if k != "seed"})
two = boot(esp("again", good))
f2 = fields(two)
check("a second boot, a different seed", bool(f1 and f2 and f1["seed"] != f2["seed"]), two)
if ARCH == "aarch64":
    el2 = boot(esp("el2", good), el2=True)
    check("EL2 with VHE, as on Sky1", passed(el2, el="0x2", e2h="0x1"), el2)
    # Not the same test: with E2H the EL1 register names reach EL2's registers.
    plain = boot(esp("el2plain", good), cpu="cortex-a57", el2=True)
    check("EL2 without VHE", passed(plain, el="0x2", e2h="0x0"), plain)
    weak = boot(esp("weak", good), cpu="cortex-a57", rng=False)
    check("no entropy but a counter", passed(weak, strong="0x0", entropy="0x4"), weak)
    cpu = boot(esp("cpu", good), rng=False)
    f = fields(cpu)
    check("RNDR", bool(f and int(f["entropy"], 16) & 2), cpu)
    fw = boot(esp("firmware", good), cpu="cortex-a57")
    check("the firmware's RNG alone", passed(fw, entropy="0x1", strong="0x1"), fw)
else:
    weak = boot(esp("weak", good), rng=False)
    check("no entropy but a counter", passed(weak, strong="0x0", entropy="0x4"), weak)

def corrupt(p):
    good(p)
    b = bytearray(open(p, "rb").read()); b[5000] ^= 1
    open(p, "wb").write(b)
t = boot(esp("corrupt", corrupt), timeout=45)
check("a damaged image is refused", "the boot image is damaged" in t and "VALANCE-KERNEL" not in t, t)
def nokernel(p): sh(f"{VIMAGE} {CHIP} {p} other={KERNEL}:65536")
t = boot(esp("nokernel", nokernel), timeout=45)
check("an image with no kernel is refused", "the boot image has no kernel" in t and "VALANCE-KERNEL" not in t, t)
t = boot(esp("noimage", lambda p: None), timeout=45)
check("no image at all is said so", "no boot image" in t and "VALANCE-KERNEL" not in t, t)
shutil.rmtree(work)
print("wrong:", wrong)
sys.exit(wrong)
