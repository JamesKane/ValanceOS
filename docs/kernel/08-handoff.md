# 08. The loader's handoff

Status: draft 0. How the machine reaches the kernel. It has run on real UEFI
firmware under QEMU, and on no board. Decided by default (V-25), so it's the owner's
to overturn.

`runtime/handoff` is the format, `boot/loader` the UEFI application, and `boot/run.py`
boots them. `boot/testkernel` isn't the kernel: it stands where the kernel will,
and checks everything below.

## At entry

On AArch64. RISC-V 64 follows.

| | |
|---|---|
| `x0` | The handoff's physical address. Every other register is undefined |
| Level | EL2 or EL1, as the firmware left it, and the handoff says which. Dropping EL2 is the kernel's choice (`kernel/02`) |
| MMU, data and instruction caches | Off |
| Interrupts | Masked: D, A, I and F |
| Stack | None yet. `stack_top`, at offset 96, is 16-byte aligned and the kernel sets `sp` |
| Boot services | Gone. Runtime services stay, in `Runtime` regions, and nothing here calls them |
| Memory | The kernel's segments in place at their addresses, with `.bss` zeroed |
| Cleaned to memory | The kernel, the bundle and the handoff |

**With the MMU off, memory behaves as Device.** An unaligned access faults, so the
kernel's first code has to be built for strict alignment. `aarch64-unknown-none` is.

On RISC-V 64 (V-37) the same loader and format are used:

| | |
|---|---|
| `a0` | The handoff's physical address |
| Level | S-mode, and the handoff says 1 |
| Translation | Off: `satp` is zero |
| Interrupts | Off: `sstatus.SIE` and `sie` are clear |
| Stack | As above |
| Entropy | `EFI_RNG_PROTOCOL` and the counter. The loader reads no CPU random source |
| Cleaned to memory | Nothing: the loader only fences. Unverified on hardware |

## What's in it

A seed, what it came from, the level, the RSDP and devicetree addresses, the bundle,
the stack and a memory map. The field layout is at the top of
`runtime/handoff/handoff.h` and `runtime/handoff/handoff.c`.

The map says what every page is, in one sorted list with neighbours merged. The
loader lays the firmware's map down first and then claims what it made, and the
later wins. That logic is in `Regions`, tested against a page-by-page model.
Firmware boot-services memory is `Free`, and only after `ExitBootServices`.

## Entropy

Q-22 ends here. The loader hashes together `EFI_RNG_PROTOCOL`, `RNDR` and the
counter, so a poor source can't weaken a good one, and the handoff says which there
were. **With only a counter it boots anyway, and `strong()` is false.** A machine with
no entropy can still run a recovery console, and refusing is the kernel's to do.

## Why it's checked twice

`parse` is the kernel's, and believes nothing, though the loader is trusted: it's a
few lines, and a bad handoff is otherwise a mystery. The loader checks the bundle's
digest before leaving, because after `ExitBootServices` it has nobody to tell.

## Measured

The table and the mutants below are AArch64's. `make test-boot-rv64` boots the RISC-V loader, and passed on 2026-12-03 at `304ecf9`.

| Boot, on real firmware | Result |
|---|---|
| EL1, firmware RNG and `RNDR` | Passes: MMU, caches, interrupts, stack, `.data`, `.bss`, bundle digest, map |
| EL2 with VHE, as on Sky1, and without | Both pass. `E2H` is read, so which one ran is known |
| Two boots | Different seeds |
| Firmware RNG alone, `RNDR`, and a counter alone | Each reported as what it was |
| A damaged image, one with no kernel, and none | Each refused, in words, on the console |

38 mutants, in `docs/evidence/handoff/`: 24 of the parser, by test, and 14 of the loader,
by booting the firmware. 37 are caught. The last is below.

The first run left 3 uncaught, and all were in the tests. At EL2 with VHE the EL1
register names reach EL2's registers, so the EL2 path had never really run. `RNDR`
hid a firmware RNG that had been ignored. And nothing checked runtime memory.

## What this doesn't do

- **Caches are untested.** QEMU's emulation has none, so removing the cache clean
  changes nothing here, and that mutant survives on purpose. A pass says nothing
  about it. It needs a board. Dirty lines in free memory aren't cleaned at all, and
  that needs thinking about before then.
- **No board.** Sky1's firmware, RAM layout and quirks are all untested. The kernel's
  fixed address may be taken there, and then the loader says so and stops.
- **No devicetree under QEMU's ACPI boot.** That path is written and has never run.
- **Free memory is sampled.** The test kernel writes the first and last page of each
  region, not every page.
- **No console, framebuffer or `ExitBootServices` retry** has been exercised: a
  serial port is assumed, the GOP framebuffer isn't passed, and the retry never fired.
- **The bindings were written from memory of the UEFI specification.** Booting shows
  the parts used are right, and shows nothing about the parts that aren't.
