# 00. Charter

Status: draft 2, 2026-12-03. Updated for the move from Rust to modern C23, and for the owner's ruling that there is no POSIX layer (O-5).

Valance is an operating system written in modern C23. It merges two bodies of design work:

- **qOS** sets the direction of the kernel and drivers: a capability microkernel whose object model represents what a system on chip actually is.
- **The desktop work** sets the direction of the desktop shell: the Capability Display System (CDS), which keeps Wayland's transaction model and replaces its authority model.

Neither covers what lies between them. A kernel and a compositor do not make an operating system. Most of these documents are that middle.

## What the owner decided

These are inputs. They are not reopened in these documents, though a document may show what one costs.

| ID | Decision | Where it lands |
|---|---|---|
| O-1 | qOS forms the direction of the kernel and drivers | [02](02-kernel-contract.md) |
| O-2 | The desktop work forms the direction of the desktop shell | [11](11-display-system.md) |
| O-3 | qOS documents are taken only when the agent iterating on them has finished. Done 2026-11-05: Valance now owns qOS's state and next steps | [02](02-kernel-contract.md) |
| O-4 | The core library rejects C's PDP-11 heritage | [03](03-core-library.md) |
| O-5 | **Revised 2026-12-03.** No POSIX layer at all. Valance builds a new modern C toolchain on its core libraries, as Lattice and SAS did for the operating systems of the 1980s and early 1990s. *Was:* a POSIX shim doing only enough to run the clang, LLVM, GCC and debugging stacks | [12](12-toolchain.md); [04](04-posix-shim.md) retired |
| O-6 | The file system assumes SD, NVMe and similar flash, not spinning disks | [05](05-storage.md) |
| O-7 | A modern networking stack | [06](06-network.md) |
| O-8 | A cohesive SDK that rejects things like Vulkan's 1000 lines for a triangle | [07](07-sdk.md) |
| O-9 | Third-party dependencies must be shallow, auditable C libraries with unused paths removed, or written in-tree | [10](10-dependency-policy.md) |
| O-10 | No reimplementing the 1970s terminal protocols. The shell follows Plan 9 | [08](08-command-environment.md) |

The "glue" the owner asked to have filled in is [09](09-system-services.md) and [12](12-toolchain.md).

## The argument

**1. The interfaces we inherited describe a machine that no longer exists.** C's strings, `errno`, `fork`, signals, the terminal and the block device all made sense on a PDP-11 with a teletype and a disk that seeks. Each now costs something real: a class of bug, a lost parallelism, or a security hole. Valance doesn't patch these. It leaves them out of every native interface.

**2. Authority is the organising idea, from the silicon up.** qOS's Lease makes a register window depend on the power that keeps it safe. CDS makes a screen capture depend on a grant. The Store, the network and the shell apply the same rule: a program can do only what its handles allow, and nothing is reachable by name alone.

**3. One way to do each thing.** The Wayland research found that variance now costs more than any missing feature. So the system has one session protocol, one wait, one error model, one capture path, one text environment.

**4. The toolchain is native.** The world's compilers are written for POSIX, and running them means carrying a POSIX personality. Plan 9 confined one as APE, Fuchsia as `fdio`, and VectraOS under D80, and the evidence from those systems is that the line holds only if it is enforced from the first port, against steady pressure. Valance carries none. It builds its own C toolchain on its core libraries, as the compiler vendors of the 1980s did for systems with no Unix under them ([12](12-toolchain.md)). The cost is stated there: no ported compilers, no C++, no Rust.

**5. Every claim carries its evidence.** This is qOS's method and it continues here. A clean result is treated as suspect until a seeded flaw shows that the check can fail.

## Principles

Numbered so that other documents can cite them.

1. **No ambient authority.** No path, name, environment variable or user id grants anything. Capabilities arrive at spawn or through a user's action.
2. **Failure is specified.** Every service states what its clients see when it dies. A crash is a normal event, not undefined behaviour.
3. **Errors are values.** Nothing aborts a process on another's behalf. Nothing fails silently.
4. **Everything is bounded.** Rings have capacities, sessions have quotas, waits have deadlines. Unbounded buffering is a defect.
5. **No hidden threads, no main thread, no modal calls.** A library doesn't take control of the program.
6. **One wait.** A program blocks in one place, covering everything it is waiting for.
7. **No safety property rests on destructors or cleanup hooks.** A skipped teardown costs its domain resources and costs nobody else anything (qOS).
8. **No direct pointer dereference into memory another agent can write.** Shared data is copied out, then validated once (qOS).
9. **Hardware and assembly boundaries are isolated.** Low-level register/MMIO/trap code lives in named, audited modules (`qk-arch-*`, `boot/loader`); core logic compiles cleanly on host with `-std=c23 -Wall -Wextra -Werror -Wswitch-enum`.
10. **Dependencies are a cost we can count.** Every line that runs on the system is one someone could read ([10](10-dependency-policy.md)).
11. *Retired 2026-12-03.* It read "guests get nothing natives lack". There are no guests (O-5).
12. **Text is UTF-8, time is nanoseconds, sizes are explicit.** There are no alternatives to negotiate.

## Non-goals

- Source or binary compatibility with Linux or with POSIX. There is no POSIX layer (O-5).
- Running Unix software. Software is written or ported natively, or it doesn't run.
- Hosting other compilers or other languages. The system's compiler is its own, and it compiles C ([12](12-toolchain.md)). Porting C++ code to C is somebody else's problem (owner, 2026-12-03).
- Terminal applications (O-10). Anything that needs cursor addressing is a window.
- Spinning disks as a design target. They may work, since they present blocks, but nothing is tuned for them.
- Legacy hardware. There is no 32-bit support and no BIOS boot.
- Using a Linux kernel, a Linux driver or its code. GPL source is not consulted ([10](10-dependency-policy.md), X.13).

## Targets

| Target | Role | Evidence behind it |
|---|---|---|
| QEMU `virt` (aarch64) | First boot, CI | qOS plan; CDS §22 |
| QEMU `virt` (riscv64) | Second ISA, which keeps the kernel's architecture seam honest (V-37) | Boots and passes its tests (`kernel/09`) |
| CIX Sky1 (Orange Pi 6 Plus) | Reference board | VectraOS measured notes; `chinese-wall` specs |
| Qualcomm SC8280XP (Radxa Dragon Q8B) | Second board | AbyssBSD measured notes |
| SpacemiT K3 (BPI-SM10) | RISC-V board, paper only so far | Board on order. No device wall as shipped (qOS 05) |

There is no x86-64 target, because qOS has no `qk-arch` for it. The consequence is in V-4.

## How to read these documents

Citations such as "qOS 04" mean [`kernel/04-rust-design.md`](kernel/README.md).

**Claim kinds**, from qOS:

- **Measured:** something in [`evidence/`](evidence/) or `experiments/` reproduces it.
- **Decided:** a choice, argued here, not tested.
- **Open:** listed in [14](14-decisions.md).
- **From memory:** recalled and not checked. Confirm it before depending on it.

**Maturity tags**, from CDS: *[Proven]* runs in production elsewhere in substantially this form, *[Adapted]* combines or changes proven designs, *[Novel]* has no precedent we found.

**Provisional numbers** are marked *(prov.)*. They are starting points to replace with measurements.

**Clauses** use RFC 2119 words. Once a draft is accepted, a clause number is stable: retire a clause and never reuse its number.

| Prefix | Document |
|---|---|
| A | [01 Architecture](01-architecture.md) |
| K | [02 Kernel contract](02-kernel-contract.md) |
| C | [03 Core library](03-core-library.md) |
| P | [04 POSIX shim](04-posix-shim.md), retired. Every P clause is retired |
| S | [05 Storage](05-storage.md) |
| N | [06 Network](06-network.md) |
| U | [07 SDK](07-sdk.md) |
| R | [08 Command environment](08-command-environment.md) |
| G | [09 System services](09-system-services.md) |
| X | [10 Dependency policy](10-dependency-policy.md) |
| bare number, as "CDS 6.1" | [11 Display system](11-display-system.md) |
| T | [12 Toolchain](12-toolchain.md) |

Other registers: **O-n** owner decisions (above), **V-n** open project decisions ([14](14-decisions.md)), **Q-n** requests to the kernel ([02](02-kernel-contract.md), and CDS §3 for Q-1 to Q-11), **AC-n** acceptance criteria (CDS §20 for AC-1 to AC-16, [13](13-roadmap.md) from AC-17).

All names are placeholders, including Valance's own library names, `vcore`, the Store and CDS (V-16).
