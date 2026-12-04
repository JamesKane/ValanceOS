# 14. Open decisions

Status: draft 1, 2026-12-03. Each row has a recommendation, so that silence has a default. Numbers are stable: retire, never reuse. Display decisions keep their own D-numbers in [11](11-display-system.md) §21.

## Needs the owner

These change other documents, and are the owner's to call.

| ID | Decision | Recommendation | Why it matters |
|---|---|---|---|
| V-30 | What C library does the native toolchain ship? Compiled code needs somewhere for the calls a compiler emits by itself, and third-party C (tier 3) expects more of ISO C than `vcore` gives. Lattice and SAS shipped a full ANSI library | **Only ISO C's pure part:** memory and string functions, arithmetic helpers, maths, sorting, formatting into sized buffers. No `FILE*`, `errno`, `environ`, locale or `signal`, which O-4 already rejects. A third-party library that wants more gets its own small shim (X.12) | It decides what "a C program" means on Valance, and how much third-party C can ever be brought in. Wanted before M5 |
| V-36 | Which Vulkan, and how conformance is shown. V-35 makes the implementation conformant so that graphics code isn't rewritten. Open are the version and extension set, and the test: Khronos's conformance suite is C++ (from memory), which nothing on Valance compiles | **Vulkan 1.3 core plus what the Renderer and WSI need, on the CPU rasteriser first and the G720 after.** Run the conformance suite from the Linux host against the implementation built for the host (T.21's seam), and say plainly which results come from Valance itself | Sets what "compliant" can be claimed to mean. Before M6 |
| V-4 | Add an x86-64 kernel target? qOS has none, and the development machine is x86-64, so QEMU runs aarch64 under TCG | **Not yet.** Stay on the two there are (V-37), and revisit at M5, when the native compiler under TCG gives a real number | Cost is a third `qk-arch`, beside AArch64 and RISC-V 64. Benefit is KVM-speed development |
| V-12 | A web engine. Nothing known passes policy. Servo and Chromium are huge, are Rust and C++, and need a POSIX environment that O-5 now excludes entirely, as well as what O-10 excludes | **Defer openly.** Don't let it erode policy by accident. Since V-29 a ported engine has nothing to run on, so the choice by M7 is between writing one and having none | A desktop without a browser serves a small audience |
| V-41 | What happens to a watch when the capability it was made with is given away? **Measured** (`kernel/09`), for a Signal and for an Endpoint watched for calls: it stays, so the new holder can't watch. **Measured** for a Signal: when that holder closes it, the old watcher is never told | **The watch ends when the capability leaves the table, moved or closed, with one last wake of its key.** The program finds the capability gone when it takes. An end that only fires at close would leave the new holder unable to watch | A WaitSet is the one wait: a sleeper with no deadline can be left for good, and a service handed a listening Endpoint can't sleep on it while its old watcher lives and holds the watch |
| V-23 | What an open can make a service fund. A client names `cells`, up to 65,536, and the service pays for its own page of that size: 4 MiB per open, on the client's word | **A maximum per service, given to `accept`,** with a small default. A client that wants more says why in its interface | CDS 5.11. Without it, opening sessions spends a service's budget |
| V-16 | Names: Valance's crates, the Store, CDS, and whether `qos` and `qOS` keep theirs | Keep placeholders until the merge | Cheap now, expensive later |

## Technical decisions with a default

| ID | Decision | Recommendation | Settled by |
|---|---|---|---|
| V-6 | *Retired (2026-12-03):* upstream the Rust target? | Superseded by V-27 (move to modern C23) | Closed |
| V-7 | *Retired (2026-12-03):* pure half of `vlibc` | Superseded by V-29. The question that remains is V-30 | Closed |
| V-32 | Is the native compiler written fresh, or adapted from a small permissively licensed one? | **Written in-tree,** reading BSD and MIT compilers as references (X.13). The owner's words were "a new modern C toolchain". Adapting one is the fallback if the first measurement of what the tree needs ([12](12-toolchain.md), "Open") says the job is larger than thought | Before M5 |
| V-33 | Which compiler builds release images while the native code generator is young? V-27 rests on IPC costs measured with clang | **Stock Clang, in the bootstrap lane,** until the native build is within a stated margin on the kernel's own measurements. The margin is set when there is a first number | M7 |
| V-34 | Store features that existed only for the shim: symbolic links (S.20) and stored file modes (S.28) | **Drop stored modes. Decide symbolic links when the native make is designed,** since build tools were their only stated user | M3 |
| V-8 | Store tree engine: CoW B+tree or Bε | B+tree behind a batch API (S.14), as a measurement and not a position: the two sibling projects disagree | Device simulator, M1 |
| V-9 | Block hash: BLAKE3-128, XXH3, AEAD tag | BLAKE3-128, or the AEAD tag on encrypted volumes. Measure on an A520 core | M1 |
| V-10 | Does the G720 give `vl::gpu` what it needs? The driver is ours now (V-31), so this is a question about the hardware and its firmware, not about panvk | Check against the hardware manuals and Mesa's MIT sources (X.13) before freezing the API. The API's shape survives either way | Before M6 |
| V-11 | Shader language | Slang, as a host tool emitting SPIR-V. WGSL lacks the pointers this design wants. Since V-31 the SPIR-V is compiled for the GPU by a first-party back end, and a host-only shader compiler means shaders can't be built on Valance: a native front end is the alternative | M6 |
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
| An SError from a program panics the kernel. It's asynchronous, so blaming the running domain may blame the wrong one. Ending it anyway is what a sibling kernel does | Before the first device window is granted | `kernel/09`, and Sky1's bus risk in [13](13-roadmap.md) |
| Whether Sky1's two quiet proofs hold on silicon. Both rest on inference (`kernel/06`, Classes), and an unconfined Master's memory rests on them | Before the GPU or VPU driver reuses memory | `kernel/06` |
| Whether Sky1's peripheral DMA is behind an SMMU: the devicetree has no SMMU nodes, so it needs the board's IORT | M7 | `kernel/06` |
| The search of `session.c` has honest peers, one-cell messages with no CapRefs, one key, one level of objects under objects, made only by the client, a client with room for all the service makes, and objects failed only by the service. A lying peer, messages over several cells and what allocates have no C test, beyond forged creations | M1 | `lib/vcore/test_session.c` |
| Two peers that each hold a refusal stop for good (V-40). A held side reads nothing, so with both rings full neither can send. **Measured** by a probe with one-cell rings: 1,000 rounds of flush and read changed nothing. It takes each side refusing the other's object while its own Reliable queue is full. The search's client never refuses | Before a service creates objects a client may refuse | V-40 |
| A creation under a destroyed object is discarded with no notice (V-39): there's no reason to give, and no status that says the parent went. One-way sends on the child vanish until its owner destroys it. A reserved reason would be a wire constant | Before an interface nests objects | CDS 6.10 |
| A creation under an object the receiver refused, or never took, is discarded with no notice, so requests on it are answered `Gone` and not with the first reason (CDS 6.10). **From reading the code:** the receiver keeps nothing of a refused ID | M1 | V-40 |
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
| V-1 | Can the compiler stacks sit outside the dependency rule? | **Yes.** Tier 4 guests: confined, and never a dependency of the OS. *Superseded 2026-12-03 by V-29:* there are no guest compiler stacks |
| V-2 | How far does "Plan 9 direction" go? | **(b).** Typed sessions are the mechanism. Any service MAY also serve a tree projection. 9P is an adapter, not the system protocol |
| V-5 | Dependency budget | **12 crates, depth 3.** Still to be restated in lines once measured |
| V-20 | Mesa in every GPU application's domain | **Accepted,** as a named `vlibc` profile with its own symbol list (P.2a). *Superseded 2026-12-03 by V-31:* there is no Mesa |
| V-3 | Project licence | **BSD-2-Clause.** Code lifted from BSD-3-Clause siblings keeps its notices (X.14) |
| V-21 | Clean-room gap in `machine/` | **Closed.** Sky1's power-domain numbers are in `sky1-soc/01` 1.3.3, and K3's names and MPXY channel are in its `GPL-2.0 OR MIT` devicetree, under MIT. Neither GPL-only header is needed. X.13 allows BSD and MIT sources directly, so no separate session was ever required |
| V-22 | How a note reaches a domain without holding the sender | **A one-way `Link` per domain, funded by the parent,** which gives the child's page away and keeps a read-only view. Posting never blocks: the same note coalesces, and a full ring of different ones is `Busy` |
| V-27 | Implementation language (2026-12-03) | **Modern C23 (`-std=c23`)**, replacing Rust across all active code (`runtime/`, `tools/`, `lib/vcore`, `boot/`, `kernel/`, `user/probe`). Decided from `../klinux/spike-summary.md`: C23 won on kernel IPC speed (159 vs 213 ring-0 cycles per send; 1,613 vs 1,786 per round trip), produced the smallest `.text` (16.5 KB vs 33.3 KB), required zero runtime hooks, and kept exhaustive per-operation coverage via tagged unions + `-Wswitch-enum -Werror -fno-jump-tables`. Historical `experiments/` remain untouched |
| V-28 | Who has authority over a kernel object (2026-12-03) | **The capability, and nothing else.** No object records an owner: an Endpoint is served by whoever holds its one server capability, a WaitSet wakes whoever sleeps on it, both can be given away, and an object is freed with the capability that stands for it. Callers queue first come, first served. Generations are 32 bits and a slot at its last one is retired. Only pages an address space owns are freed with it. Chosen over binding an Endpoint to its first server, which would stop a supervisor handing a listening Endpoint to a restarted service (`kernel/09`) |
| V-29 | Is there a POSIX layer? (2026-12-03) | **No, none at all.** Ruled by the owner, revising O-5: rather than a shim for ported compilers, Valance builds a new modern C toolchain on its core libraries, as Lattice and SAS did for the operating systems of the 1980s and early 1990s. [04](04-posix-shim.md) and every P clause are retired, `vlibc` and the guest tier are gone, and [12](12-toolchain.md) is rewritten. It retires V-1 and V-7, leads to V-31, and raises V-30, V-32, V-33 and V-34 |
| V-31 | How does the GPU stack run with no `vlibc`? (2026-12-03) | **It is written from scratch, natively.** Ruled by the owner: "Mesa/Vulkan/etc are reimplemented from scratch on native." No Mesa, no panvk, no lavapipe. The Vulkan implementation, the Mali driver and its shader compiler are first-party C23 on `vcore`. This overrides CDS 8.28 and D-3, removes Mesa from the named C libraries ([10](10-dependency-policy.md)), and is completed by V-35. Arm's `mali_csffw.bin` is firmware and still needed (X.15) |
| V-35 | What "Vulkan, reimplemented" covers (2026-12-03) | **A Vulkan-compliant native replacement.** Ruled by the owner: "we write a Vulkan compliant native replacement. The goal is to be able not rewrite graphics code." Vulkan stays the graphics interface and conformance is the target, so code written to Vulkan, and shaders in SPIR-V, work unchanged. Vulkan is used because it is the open standard. That such code is often C++ changes nothing: porting C++ to C is somebody else's problem. A feature list cut to first-party needs was proposed and rejected. Raises V-36 |
| V-37 | Why a second kernel architecture now (2026-12-03) | **To hold the architecture seams.** Said by the owner: "RV64 was added since the architectural seams were being lost." Derived from the tree, not part of that statement: the seam is `kernel/qk-core/qk_arch.h`, each backend is a `kernel/qk-arch-*` directory, `machine/virt_rv64.mach` describes the second target, and none of it schedules the K3 board, which is still on paper ([00](00-charter.md), Targets) |
| V-38 | What a full queue does to the messages that make or end objects (2026-12-03) | **It never drops them.** Ruled by the owner, of the recommendations put to them: "go with the recommendations". The rule, in Claude's words: overflow keeps a queued creation or destructor, and one with no room is refused whole with `WOULD_BLOCK`, on either side. They count against the Reliable limit, so the queue stays bounded (CDS 6.14). `FAILED` notices are still droppable, and covered by Reset, except refusals (V-40) | CDS 6.15, which doesn't say. Measured before the rule: a dropped announcement closed the client's session |
| V-39 | How a receiver knows a message it discards was a creation (2026-12-03) | **The header says.** Ruled by the owner, of the recommendations put to them: "go with the recommendations". The rule, in Claude's words: bit 7 of the class byte marks a creation, which is Reliable, expects no reply, and has the new ID leading its body after the CapRefs. The receiver counts the ID as it reads the message, whether the object is wanted or not, and adopts only the ID in hand. Under a failed object it refuses the new one for the same reason. **Claude's default, not part of the ruling:** under a destroyed one it says nothing, and requests on the child are answered `Gone` | CDS 6.9 to 6.11. Measured before the rule: both closed the session |
| V-40 | What a request on a refused object is answered with (2026-12-03) | **The reason the creation failed** (CDS 6.10). Ruled by the owner, of the recommendations put to them: "go with the recommendations". The rule, in Claude's words: the refusing side keeps nothing and answers `Gone`; the creator, which has the reason from the notice, puts it in place of `Gone`. So the notice must arrive first: overflow never drops a refusal, and one with no room is held, with nothing more read until it's queued. This replaces V-38's last sentence for refusals | CDS 6.10. A session needs at least one Reliable place. The hold is searched from one side only: two peers that both hold can stop for good (known gaps) |
