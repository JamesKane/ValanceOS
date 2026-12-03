# 07. The boot image

Status: draft 0. How programs reach the kernel. Decided by default (V-24), so
it's the owner's to overturn. Nothing here has booted.

`runtime/bootimage` is the format and `tools/vimage` writes it.

## The argument

Four things already decided leave little room:

- ELF parsing belongs in user space (G.6, Q-17), so the kernel can't parse ELF.
- The kernel builds the static fabric itself (04), so it has to load programs.
- A parent restarts a crashed child (G.1), so an image has to outlive boot.
- The kernel takes no dependencies (tier 0 in [10](../10-dependency-policy.md)), so any hash in it is ours.

So a host tool does the ELF work at build time and writes a table the kernel can
read. Programs that aren't in a bundle stay ELF, and are loaded in user space.

## The format

An **image** is one program, self-contained: a header, a table of segments, then
page-aligned bytes. It's what `spawn` takes, and what a parent keeps. A **bundle** is
a digest, a chip's name and a directory of images. The field layout is at the top
of `runtime/bootimage/bootimage.h` and `runtime/bootimage/bootimage.c`.

| Rule | Why |
|---|---|
| Nothing above `USER_TOP` | `machc` places windows from there, so a program can't be linked over a device |
| Page 0 stays unmapped | A null pointer has to fault |
| W^X, with no exceptions | Q-15 |
| Segments and images in order, each with pages of its own | One image has one encoding, and no two share memory |
| Reserved fields are zero | A later version can use them |
| The entry is in executable bytes from the file | Not in data, and not in zeros |
| A chip's name in the bundle | Its programs are linked against that chip's fixed addresses |

`parse` takes no heap and doesn't panic. An encoding is canonical, so the same
programs give the same bytes, whatever order they're named in. `write` parses what
it writes before returning it, so there's one set of rules.

## What's refused

`vimage` refuses what the format can't carry, because a silent drop would boot
something else: thread-local data (Q-18), and anything dynamic (V-17). It also
refuses unknown chip names (anything not listed in `runtime/manifest/chips.h`)
and any ELF whose architecture does not match the chip. It starts a segment at
its page with zeros, so no ELF header or neighbouring section comes along.

## Measured

| Check | Result |
|---|---|
| Rules, each broken alone | every `BiBad`, in `runtime/bootimage/test_format.c` |
| Hostile bytes | 1,000,000 mutated images, no panic, and every one accepted is sound |
| Flipped bits | 3,000, all found |
| SHA-256 | FIPS vectors, the padding edges, and `sha256sum` on a real bundle |
| A real aarch64 program | Byte for byte against `readelf`, reproducible, with `.bss` kept out of the file |
| Parser and tool mutants | 30 of 30 caught, `docs/evidence/image/` |
| A bundle against Sky1's manifest | Names and chip both have to agree |

## What this doesn't do

- **The digest isn't a signature.** It finds corruption and truncation, and proves
  nothing about who built the image. Verified boot (G.0, G.12, AC-28) needs a
  signature, a key, and a place to keep it. None is here.
- **Only a test kernel has been loaded** (08). No segment has been mapped with its
  flags, and no domain has been started from one.
- **No TLS.** Thread-local storage (`PT_TLS`) needs Q-18 and a field here. Version 2.
- **aarch64 and riscv64.** A bundle doesn't state its ISA: its chip implies it, and `vimage` enforces that every ELF matches the chip.
- **One author.** The format, the tests and the mutants are the same hand's work,
  which is weaker than a review (04).

## Entropy

Q-22 asked for a seed in the manifest. A manifest is generated source, the same on
every board. The boot image is no better: it's verified and read-only (G.0), so a
seed there is the same on every boot. **The seed has to come from the loader,
fresh each boot,** from `EFI_RNG_PROTOCOL` or `RNDR`, through the handoff (08).
