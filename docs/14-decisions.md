# 14. Open decisions

Status: draft 1, 2026-12-03. Each row has a recommendation, so that silence has a default. Numbers are stable: retire, never reuse. Display decisions keep their own D-numbers in [11](11-display-system.md) §21.

## Needs the owner

These change other documents, and are the owner's to call.

| ID | Decision | Recommendation | Why it matters |
|---|---|---|---|
| V-4 | Add an x86-64 kernel target? qOS has none, and the development machine is x86-64, so QEMU runs aarch64 under TCG | **Not yet.** Stay on aarch64, and revisit at M5, when rustc under TCG gives a real number | Cost is a third `qk-arch`. Benefit is KVM-speed development |
| V-12 | A web engine. Nothing known passes policy. Servo and Chromium are huge, and need much of what O-5 and O-10 exclude | **Defer openly.** Don't let it erode policy by accident. Decide by M7 whether to accept a named, sandboxed exception | A desktop without a browser serves a small audience |
| V-23 | What an open can make a service fund. A client names `cells`, up to 65,536, and the service pays for its own page of that size: 4 MiB per open, on the client's word | **A maximum per service, given to `accept`,** with a small default. A client that wants more says why in its interface | CDS 5.11. Without it, opening sessions spends a service's budget |
| V-16 | Names: Valance's crates, the Store, CDS, and whether `qos` and `qOS` keep theirs | Keep placeholders until the merge | Cheap now, expensive later |

## Technical decisions with a default

| ID | Decision | Recommendation | Settled by |
|---|---|---|---|
| V-6 | *Retired (2026-12-03):* upstream the Rust target? | Superseded by V-27 (move to modern C23) | Closed |
| V-7 | Pure half of `vlibc` | llvm-libc, selected by entrypoint, as in NeoVectra ADR-0033 | Before M5 |
| V-8 | Store tree engine: CoW B+tree or Bε | B+tree behind a batch API (S.14), as a measurement and not a position: the two sibling projects disagree | Device simulator, M1 |
| V-9 | Block hash: BLAKE3-128, XXH3, AEAD tag | BLAKE3-128, or the AEAD tag on encrypted volumes. Measure on an A520 core | M1 |
| V-10 | Does panvk on G720 expose what `vl::gpu` needs? | Check Vulkan features before freezing the API. The API's shape survives either way | Before M6 |
| V-11 | Shader language | Slang, as a host tool. WGSL lacks the pointers this design wants. `rust-gpu` worth a look | M6 |
| V-13 | TLS provider | Trimmed audited C library (e.g. BearSSL / BoringSSL subset) under X.8. Check for post-quantum key exchange | Before M3 |
| V-14 | Wi-Fi | No design yet. Needs a survey of chips and firmware for target boards | M7 |
| V-15 | No SSH server | `cpu` over Noise only. An SSH client stays possible for git | Decided unless the owner objects |
| V-26 | How the first kernel shares a CPU | Round robin with a 10 ms slice, armed only at dispatch, until SchedContext (Q-7). 10 ms is a placeholder: there's no board to measure it on (`kernel/09`) | M2 |
| V-25 | Entry state and handoff | MMU and caches off, `x0` the handoff, at the firmware's EL. A weak seed boots and says so, and refusing is the kernel's (`kernel/08`) | M2 |
| V-24 | Boot image format | A flat, canonical table written at build time by `tools/vimage`, with a SHA-256 digest and no ELF in the kernel (`kernel/07`). Signing is separate and not designed | M2 |
| V-17 | Are native programs statically linked? | Yes, with only the SDK's C ABI dynamic (C.21) | M2 |
| V-18 | *Retired (2026-12-03):* Cargo's network | Superseded by V-27 (plain `Makefile` in C23, offline by default) | Closed |
| V-19 | Native editor | Acme's model with modal keys available. Needed before M7 ends, since O-10 removes the alternatives | M7 |

## Kernel requests

Q-1 to Q-25 are in [02](02-kernel-contract.md). Q-3, Q-4, Q-5, Q-24 and Q-25 are designed and tested. Next: Q-6 (badges, for session identity). Blocking later: Q-12, Q-13, Q-15, Q-16, Q-17, Q-18, Q-20.

## Known gaps

Things nobody has designed yet, in rough order of how soon they bite.

| Gap | First needed | Where |
|---|---|---|
| Whether Sky1's two quiet proofs hold on silicon. Both rest on inference (`kernel/06`, Classes), and an unconfined Master's memory rests on them | Before the GPU or VPU driver reuses memory | `kernel/06` |
| Whether Sky1's peripheral DMA is behind an SMMU: the devicetree has no SMMU nodes, so it needs the board's IORT | M7 | `kernel/06` |
| `session-check`'s `full` shape doesn't finish, so two objects with deep queues together are unexplored | M1 | `experiments/session` |
| `check-ipc` doesn't model calls as a wait source. The edge rule rests on tests, not exhaustion | M1 | `kernel/04` |
| `Loop` has no completion rings or executor yet (C.11). Completions are a Signal and the program's own ring | M2 | C.12 |
| An unhandled `interrupt` or `hangup` doesn't end the domain yet (R.11): `qos` has no exit | M1 | R.11 |
| A per-client limit on a server's table, so a full table can't block other callers | M1 | `kernel/04` |
| The rest of Q8B and K3 in `machc`, and their manifests | M1 | qOS 06 |
| Sky1's manifest: real budgets | M1 | `kernel/06` |
| Budgets, lease deadlines, blocking `recv` with a direct switch, and a high-half kernel. The object graph is in | M2 | `kernel/09` |
| Whether the handoff's cache cleaning is right: QEMU can't show it, and dirty lines in free memory aren't cleaned | M7 | `kernel/08` |
| Signing the boot image: the digest finds corruption, not forgery (G.12) | M4 | `kernel/07` |
| Device manager interfaces, and how PCIe enumeration meets the supply server | M3 | G.8 |
| Boot image contents and size | M4 | G.0 |
| Whole-system suspend in the Lease checker | M7 | G.22 |
| Audio specification | M8 | G.20, CDS D-10 |
| Web engine, Wi-Fi, media | Unscheduled | [09](09-system-services.md) |
| Multi-user | Unscheduled | CDS 15.9 |

## Closed

Ruled by the owner on 2026-11-05.

| ID | Decision | Ruling |
|---|---|---|
| V-1 | Can the compiler stacks sit outside the dependency rule? | **Yes.** Tier 4 guests: confined, and never a dependency of the OS |
| V-2 | How far does "Plan 9 direction" go? | **(b).** Typed sessions are the mechanism. Any service MAY also serve a tree projection. 9P is an adapter, not the system protocol |
| V-5 | Dependency budget | **12 crates, depth 3.** Still to be restated in lines once measured |
| V-20 | Mesa in every GPU application's domain | **Accepted,** as a named `vlibc` profile with its own symbol list (P.2a) |
| V-3 | Project licence | **BSD-2-Clause.** Code lifted from BSD-3-Clause siblings keeps its notices (X.14) |
| V-21 | Clean-room gap in `machine/` | **Closed.** Sky1's power-domain numbers are in `sky1-soc/01` 1.3.3, and K3's names and MPXY channel are in its `GPL-2.0 OR MIT` devicetree, under MIT. Neither GPL-only header is needed. X.13 allows BSD and MIT sources directly, so no separate session was ever required |
| V-22 | How a note reaches a domain without holding the sender | **A one-way `Link` per domain, funded by the parent,** which gives the child's page away and keeps a read-only view. Posting never blocks: the same note coalesces, and a full ring of different ones is `Busy` |
| V-27 | Implementation language (2026-12-03) | **Modern C23 (`-std=c23`)**, replacing Rust across all active code (`runtime/`, `tools/`, `lib/vcore`, `boot/`, `kernel/`, `user/probe`). Decided from `../klinux/spike-summary.md`: C23 won on kernel IPC speed (159 vs 213 ring-0 cycles per send; 1,613 vs 1,786 per round trip), produced the smallest `.text` (16.5 KB vs 33.3 KB), required zero runtime hooks, and kept exhaustive per-operation coverage via tagged unions + `-Wswitch-enum -Werror -fno-jump-tables`. Historical `experiments/` remain untouched |
| V-28 | Who has authority over a kernel object (2026-12-03) | **The capability, and nothing else.** No object records an owner: an Endpoint is served by whoever holds its one server capability, a WaitSet wakes whoever sleeps on it, both can be given away, and an object is freed with the capability that stands for it. Callers queue first come, first served. Generations are 32 bits and a slot at its last one is retired. Only pages an address space owns are freed with it. Chosen over binding an Endpoint to its first server, which would stop a supervisor handing a listening Endpoint to a restarted service (`kernel/09`) |
