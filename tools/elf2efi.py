#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Convert a static-PIE ELF64 (RISC-V 64) into a W^X PE32+ UEFI application.

lld-link does not support RISC-V COFF, so we link boot/loader with ld.lld
-static -pie --image-base=0x1000 and wrap its PT_LOAD segments into separate
RX (.text) and RW (.data) PE32+ sections, translating R_RISCV_RELATIVE
relocations into a PE .reloc section of IMAGE_REL_BASED_DIR64 fixups."""
import struct
import sys

PT_LOAD = 1
PF_W = 2
SHT_RELA = 4
R_RISCV_RELATIVE = 3
IMAGE_FILE_MACHINE_RISCV64 = 0x5064
IMAGE_SUBSYSTEM_EFI_APPLICATION = 10
IMAGE_REL_BASED_DIR64 = 10


def align(v: int, a: int) -> int:
    return (v + a - 1) & ~(a - 1)


def main() -> int:
    if len(sys.argv) != 3:
        sys.stderr.write("usage: elf2efi.py <in.elf> <out.efi>\n")
        return 1
    raw = open(sys.argv[1], "rb").read()
    if raw[:4] != b"\x7fELF" or raw[4] != 2 or raw[5] != 1:
        sys.stderr.write("elf2efi: not a 64-bit little-endian ELF\n")
        return 1

    e_entry, e_phoff, e_shoff = struct.unpack_from("<QQQ", raw, 24)
    e_phentsize, e_phnum, e_shentsize, e_shnum = struct.unpack_from("<HHHH", raw, 54)

    rx_segs = []
    rw_segs = []
    for i in range(e_phnum):
        p_type, p_flags, p_off, p_va, _, p_fsz, p_msz, _ = struct.unpack_from(
            "<IIQQQQQQ", raw, e_phoff + i * e_phentsize
        )
        if p_type == PT_LOAD and p_msz > 0:
            if p_flags & PF_W:
                rw_segs.append((p_va, p_off, p_fsz, p_msz))
            else:
                rx_segs.append((p_va, p_off, p_fsz, p_msz))
    if not rx_segs:
        sys.stderr.write("elf2efi: no RX PT_LOAD segments\n")
        return 1

    # Build RX section (.text) from min(rx_va) to max(rx_end).
    rx_rva = min(s[0] for s in rx_segs) & ~0xFFF
    rx_end = max(s[0] + s[3] for s in rx_segs)
    if rx_rva != 0x1000:
        sys.stderr.write(f"elf2efi: expected RX base 0x1000, got 0x{rx_rva:x}\n")
        return 1
    rx_vsize = rx_end - rx_rva
    rx_rsize = align(max(s[0] + s[2] for s in rx_segs) - rx_rva, 0x200)
    rx_blob = bytearray(rx_rsize)
    for va, off, fsz, _ in rx_segs:
        if fsz > 0:
            dst = va - rx_rva
            rx_blob[dst : dst + fsz] = raw[off : off + fsz]

    # Build RW section (.data) if present.
    has_rw = bool(rw_segs)
    if has_rw:
        rw_rva = min(s[0] for s in rw_segs) & ~0xFFF
        if rw_rva < align(rx_rva + rx_vsize, 0x1000):
            sys.stderr.write("elf2efi: RW segment overlaps RX page\n")
            return 1
        rw_end = max(s[0] + s[3] for s in rw_segs)
        rw_vsize = rw_end - rw_rva
        rw_fend = max(s[0] + s[2] for s in rw_segs)
        rw_rsize = align(max(0, rw_fend - rw_rva), 0x200)
        rw_blob = bytearray(rw_rsize)
        for va, off, fsz, _ in rw_segs:
            if fsz > 0:
                dst = va - rw_rva
                rw_blob[dst : dst + fsz] = raw[off : off + fsz]
    else:
        rw_rva = align(rx_rva + rx_vsize, 0x1000)
        rw_vsize = 0
        rw_rsize = 0
        rw_blob = bytearray()

    # Collect R_RISCV_RELATIVE relocations from SHT_RELA sections.
    reloc_rvas = []
    for i in range(e_shnum):
        sh_type = struct.unpack_from("<I", raw, e_shoff + i * e_shentsize + 4)[0]
        if sh_type != SHT_RELA:
            continue
        sh_off, sh_size = struct.unpack_from("<QQ", raw, e_shoff + i * e_shentsize + 24)
        sh_entsize = struct.unpack_from("<Q", raw, e_shoff + i * e_shentsize + 56)[0]
        if sh_entsize < 24:
            continue
        for off in range(sh_off, sh_off + sh_size, sh_entsize):
            r_offset, r_info, r_addend = struct.unpack_from("<QQq", raw, off)
            r_type = r_info & 0xFFFFFFFF
            if r_type == R_RISCV_RELATIVE:
                val = r_addend & 0xFFFFFFFFFFFFFFFF
                if rx_rva <= r_offset <= rx_rva + len(rx_blob) - 8:
                    struct.pack_into("<Q", rx_blob, r_offset - rx_rva, val)
                elif has_rw and rw_rva <= r_offset <= rw_rva + len(rw_blob) - 8:
                    struct.pack_into("<Q", rw_blob, r_offset - rw_rva, val)
                reloc_rvas.append(r_offset)
            elif r_type != 0:
                sys.stderr.write(f"elf2efi: unsupported relocation type {r_type}\n")
                return 1

    # Build PE .reloc section grouped by 4 KiB pages.
    reloc_rvas.sort()
    reloc_blob = bytearray()
    idx = 0
    while idx < len(reloc_rvas):
        page = reloc_rvas[idx] & ~0xFFF
        entries = []
        while idx < len(reloc_rvas) and (reloc_rvas[idx] & ~0xFFF) == page:
            entries.append((IMAGE_REL_BASED_DIR64 << 12) | (reloc_rvas[idx] & 0xFFF))
            idx += 1
        if len(entries) & 1:
            entries.append(0)
        reloc_blob += struct.pack("<II", page, 8 + 2 * len(entries))
        for e in entries:
            reloc_blob += struct.pack("<H", e)
    if not reloc_blob:
        reloc_blob += struct.pack("<IIHH", 0, 12, 0, 0)

    reloc_vsize = len(reloc_blob)
    reloc_rsize = align(reloc_vsize, 0x200)
    reloc_blob += b"\x00" * (reloc_rsize - reloc_vsize)

    reloc_rva = align(rw_rva + rw_vsize, 0x1000)
    size_of_image = align(reloc_rva + reloc_vsize, 0x1000)
    size_of_headers = 0x200

    sections = []
    file_off = size_of_headers
    sections.append((b".text\x00\x00\x00", rx_vsize, rx_rva, rx_rsize, file_off, 0x60000020, rx_blob))
    file_off += rx_rsize
    if has_rw:
        sections.append((b".data\x00\x00\x00", rw_vsize, rw_rva, rw_rsize, file_off, 0xC0000040, rw_blob))
        file_off += rw_rsize
    sections.append((b".reloc\x00\x00", reloc_vsize, reloc_rva, reloc_rsize, file_off, 0x42000040, reloc_blob))

    dos = bytearray(0x40)
    dos[0:2] = b"MZ"
    struct.pack_into("<I", dos, 0x3C, 0x40)

    coff = struct.pack(
        "<4sHHIIIHH",
        b"PE\x00\x00",
        IMAGE_FILE_MACHINE_RISCV64,
        len(sections),
        0,
        0,
        0,
        240,
        0x0206,
    )

    opt = bytearray(240)
    struct.pack_into(
        "<HBBIIIIIQIIHHHHHHIIIIHHQQQQII",
        opt,
        0,
        0x020B,
        0,
        0,
        rx_rsize,
        rw_rsize + reloc_rsize,
        0,
        e_entry,
        rx_rva,
        0,
        0x1000,
        0x200,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
        size_of_image,
        size_of_headers,
        0,
        IMAGE_SUBSYSTEM_EFI_APPLICATION,
        0,
        0,
        0,
        0,
        0,
        0,
        16,
    )
    struct.pack_into("<II", opt, 112 + 5 * 8, reloc_rva, reloc_vsize)

    sec_hdrs = bytearray()
    for name, vsize, rva, rsize, foff, chars, _ in sections:
        sec_hdrs += struct.pack("<8sIIIIIIHHI", name, vsize, rva, rsize, foff, 0, 0, 0, 0, chars)

    hdr = dos + coff + opt + sec_hdrs
    assert len(hdr) <= size_of_headers
    hdr += b"\x00" * (size_of_headers - len(hdr))

    with open(sys.argv[2], "wb") as f:
        f.write(hdr)
        for s in sections:
            f.write(s[6])
    return 0


if __name__ == "__main__":
    sys.exit(main())
