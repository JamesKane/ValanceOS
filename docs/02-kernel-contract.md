# 02. Kernel contract

Status: draft 2, 2026-12-03. qOS is merged, and Valance owns it. The active kernel and runtime are implemented in modern C23. The kernel's design record is [`kernel/`](kernel/README.md). This document says what the rest of Valance needs from the kernel, what was audited at the merge, and what's still open. "qOS 04" means `kernel/04-rust-design.md` (the historical Rust design; the C23 shift is recorded in `kernel/03-language.md`).

A first C23 kernel exists (`kernel/09`): it runs 31 EL0 programs in isolation under QEMU with timer preemption, and has the object graph: domains, calls, Signals, WaitSets and leases, with a capability as the only authority (V-28). The historical prototype of the object graph is in `experiments/lease`.

## The boundary

| Valance assumes | From | Evidence |
|---|---|---|
| A capability microkernel with typed, move-only handles | qOS 02, 04 | Compile-fail cases and attacks |
| Four behaviours: Call, Signal, Flow, Supply | qOS 01, 02 | Held on three chips (qOS 05) |
| Drivers and servers in user space, audited C23 on `vcore` | qOS 03, 04 | `../klinux/spike-c` and `kernel/09` |
| Drivers see only leases, and a supply server owns bring-up order | qOS 04 | Decided, from three unrelated supply chains |
| Domains made at run time, paying from budgets, killed only by their parent | qOS 04 | `check-domains` |

- **K.1** Only `vcore` and generated manifests/headers MAY call kernel system calls directly. Drivers use the typed handle wrappers and MMIO helpers, as qOS's rules intend.
- **K.2** Valance documents MUST cite `kernel/` for qOS's rules, and MUST NOT restate them, so there is one source of truth.
- **K.3** A requirement on the kernel MUST appear as a Q-number below. It MUST NOT be met by quietly assuming a mechanism the kernel doesn't have.
- **K.4** *Retired at the merge:* its condition, that results reproduce here before a kernel property is marked *Measured*, is met. See below.
- **K.5** All kernel design and implementation work lives in this repository.

## The merge

Done 2026-11-05, on the owner's word.

**What was taken:** all 234 files from the qOS snapshot, hashed in [`provenance/qos-snapshot.sha256`](provenance/qos-snapshot.sha256) (hash of that manifest: `f4c5f175…c48d2`). Documents 01 to 06 and the README went to `docs/kernel/`. `experiments/`, `machine/` and `tools/` went to the top level, unchanged. `docs/06` and `machine/` and `tools/machc` weren't in the merge plan, because they appeared after it was written.

**Was qOS really finished?** Yes. Its last edit was 09:51. A shell belonging to its session was still alive, but that was stale, dating from 06:19. The merge took a snapshot anyway, and rechecked it afterwards.

**What was changed in `kernel/`:** only `README.md`'s links and a merge note, and the pointer at the head of 04's table of requests. The text is otherwise qOS's, including its status lines.

**Results, rerun here:**

| Suite | Result here | Against qOS |
|---|---|---|
| `tools/machc/test.py` | 17 of 17 bad descriptions rejected for the right reason | Same |
| `tools/import_maps.py` | Three maps regenerated | Byte-identical |
| `experiments/shape/run.py` | 42 of 42 rejected | Verdicts identical |
| `experiments/shape/attacks.sh` | 40 blocked, 6 argued harmless. Hot path 8 on aarch64 (C 9), 8 on riscv64 (C 8) | Same |
| `experiments/shape/audit.py` | 8 safe functions, 8 listed | Same |
| `experiments/enforce/run.py` | Exit 0 | Identical, apart from random temp paths in 10 error messages |
| `experiments/enforce/cost/run.sh` | Ran. Output spot-read, not compared line by line | Not compared |
| `experiments/boards/pages.py` | 24 pages, 76 sub-page blocks | Same |
| `check-domains` | 976,234 states hold, 8 flaws caught | Identical |
| `experiments/lease/run-all.sh` | 7 scenarios hold, 84.3 million states, 25 of 25 flaws caught, no action unfired | `results.txt` byte-identical |

These are the results at the merge. Later figures are in `kernel/`, whose suites have since grown.

## State of the requests

Q-1 to Q-11 came from CDS. "qOS says" is 04's table. "Audit" is what reading the code at the merge found, where that differs.

| ID | Request | qOS says | Audit |
|---|---|---|---|
| Q-1 | Run-time Domains, Endpoints, Signals, and kill | Done | Agreed. Limit: only a parent can kill, which reaches CDS 10.8 and 16.1 (Q-25) |
| Q-2 | Frame pools | Done | Agreed, and AC-15 as below |
| Q-3 | Capabilities in replies | Done | Was blocking at the merge: a reply couldn't carry one, so an application could never receive anything. **Designed and tested**, see below |
| Q-4 | Death notice | Done | **Designed and tested,** as a WaitSet source |
| Q-5 | Clock, timer, `wait` on Signals | Done | Was blocking: a program with no lease couldn't block at all. **Designed and tested:** WaitSet, `Clock`. Also needs `recv` that doesn't block (`try_recv`): see `kernel/04`, The one wait |
| Q-6 | Who mints badges | Built on the fake kernel: `badged` is tested by sessions, `Minter` isn't yet | Agreed |
| Q-7 | SchedContext | Accepted, not built | Agreed. `qos` has no thread or SchedContext type yet: `scoped` is a stub |
| Q-8 | Adopting leases | Withdrawn | Stands. A restarted provider adopting its leases remains open in 04 |
| Q-9 | Bounded Ring and bounds | Done | Agreed. `Ring<T>` is now for device rings, and should insist on a power of two (04). Sessions use `Link` |
| Q-10 | 64-bit single-copy load | Done | Agreed: `ReadMap::load64` |
| Q-11 | Counted holders | Done | Agreed |

**Frame pools (AC-15):** passes in all three pool scenarios, reproduced here: `sky1-pool`, `q8b-pool` and `k3-pool`, with `SecondLendReplaces` caught. The limits matter. It's one Memory, because two outgrew 27 GB unfinished, so a bug needing two pools wouldn't show. Per-Master rights and the frame protocol aren't modelled. CDS, the Store and `netd` all rest on this result (A.12).

### Requests from the rest of Valance

Each entry says how it fits the existing object model. None adds a thirteenth object. None is built. "Fits" is argument, not test.

| ID | Request | Needed by | Priority | How it fits |
|---|---|---|---|---|
| Q-12 | **Debug capability.** Stop and resume threads, read and write registers including FP and SIMD, read and write memory, single-step, hardware breakpoints, and events to an Endpoint | `debugd` (T.10), crash capture | **Blocking** for debugging | `Child` can't be sent, so a parent mints a separate sendable capability. A debugger holding a stopped driver past its deadline is safe: holders are already non-cooperative in the checker, and the driver takes a fault on resume |
| Q-13 | **User-mode pager.** A Memory whose missing pages come from a server | File mapping (S.22), lazy loading, compilers | **Blocking** for the toolchain | The largest request. Pager-backed pages MUST NOT reach a Master unless pinned, and a dead or stalled pager needs a defined outcome for the faulting thread. Needs its own checker module |
| Q-14 | **Fault delivery.** To a handler in the domain, or a supervisor Endpoint | Crash capture (G.19), stack guards. Also defines what rule 5's "a page fault in one process" actually does | High | Message on an Endpoint |
| Q-15 | **Execute mappings** under a right, W^X | Any program loader | **Blocking** | A right on Memory, in the `R` parameter's style |
| Q-16 | **Address-space control.** Reserve, fixed address, partial protect and unmap, guard pages | Stacks, allocators, ELF loading, `mmap` | **Blocking** | `map` and `unmap` exist in the table. `qos` has only whole-object maps |
| Q-17 | **Build a child's address space.** Narrowed: `spawn` exists, and takes one `image`, which `kernel/07` now states. ELF parsing belongs in user space (G.6), so a parent needs to map into the child, and set entry, stack and thread pointer | Spawn (C.17) | **Blocking** | Extends `Own<CanSpawn>` |
| Q-18 | **Thread state.** `thread_start` with entry, stack and thread pointer; FP, SVE and RVV context; core classes | TLS, everything | **Blocking** | With Q-7 |
| Q-19 | **Wake one thread cheaply** on a contended lock. `Signal::raise` exists. Measure parking on a Signal first, and ask for a futex-like call only if that's too slow (C.15) | `Mutex`, `std` | High | Needs Q-5 |
| Q-20 | **Discovered devices.** `Window<C>` and `Found<'id>` exist, but only `genesis` makes one. A bus server needs `stream_mint`, `line_mint` and `window_mint`, and MSI as Lines. A Line isn't yet in the checker (04, Open) | NVMe, NICs, USB (G.8) | **Blocking** for real hardware | Already in the call table |
| Q-21 | **Memory pressure.** A Signal, and a read of budget and use | Store cache (S.24), pools | Medium | Budget is already on the Domain |
| Q-22 | **Entropy at boot.** A seed from the loader, fresh each boot. Not in the manifest or the boot image: both are the same every time. **Designed and tested** on real firmware under QEMU (`kernel/08`) | TLS, ASLR | High | Done, with the kernel to consume it |
| Q-23 | **Trace and PMU** | G.21 | Low | |
| Q-24 | **Cacheable CPU-shared Memory, and a ring over it.** **Designed and tested:** `Memory<R, Shared>` and `Link`. Ring leaves the kernel's objects, which closes CDS D-15 | Sessions, so everything (A.7) | Done | 04 |
| Q-25 | **Parents in the manifest.** **Designed and tested:** `under` and `top`, `DOMAINS`, generated `Child` capabilities, checked by `machc` (06) | Supervision | Done | 06 |

Also carried from `kernel/` and needing a decision here:

- Depth limit on the domain tree (04, Open). rc nests, so the limit must be generous, and making anything walks the ancestors.
- Sky1's largest bundle has 3 supplies, and the checker's kernel has room for 2 parents (06).
- `check-domains`' budgets count kernel objects, and pages have to be charged the same way.
- Single kernel lock: NVMe at full rate on many cores is the first likely strain.
- The call table says "about twenty-five" and lists more, and `qos.rs`'s calls still don't line up with it one for one. Reconcile before `qk-core` implements them.

## What the rest of Valance doesn't need from the kernel

| Not a kernel feature | Instead |
|---|---|
| Paths, files, mounts | Namespaces are per-domain tables in `vcore` ([08](08-command-environment.md)) |
| Users, groups | Session Authority and AppIdentity (CDS 4.1, 5.2) |
| Signals | Notes are messages (R.11) |
| Terminals | None anywhere (O-10) |
| Sockets, packets | `netd` |
| Page cache | The Store (S.24) |
| `fork` | Not offered (C.17) |
| Timelines | Memory records (CDS 8.21) |

## Provenance

Some facts in `machine/` were first read from two GPL-only headers, `sky1-power.h` and `k3_pmu.h`, which X.13 doesn't allow. **Both are resolved (V-21), and neither header is needed:**

- Sky1's power-domain numbers are in `sky1-soc/01` 1.3.3, in agreement with `machine/`, and `sky1.mach` cites it. One was wrong on its path: `pd_mmhub_smmu` said mailbox, and power domains go over SMC.
- K3's five domain names and its MPXY channel are in the vendor devicetree, `k3.dtsi`, `k3-dp0.dtsi` and `k3-dp1.dtsi`, which are `GPL-2.0 OR MIT`, taken under MIT.
- The map importer reads the BSD-3-Clause `sky1.dtsi`, SpacemiT's manual and a board dump, and nothing GPL.

## What's next for the kernel

In order.

Results below that name Rust files or `experiments/` were measured on the Rust tree. The C23 rewrite (V-27) didn't carry over `Link`, `Loop` or the session checker, so those figures say nothing about the C. A new C session checker, with narrower coverage, is `lib/vcore/test_session.c` (C.10).

1. `vcore::session`: CDS §6 on `Link`, `WaitSet` and capability calls. **Measured on the fake kernel, 2026-11-05:** opens, calls, deposits, deaths and a lying peer (`lib/vcore/tests/session.rs`), and `session-check`. `vcore::wait::Loop` (C.12) runs above it. Left: what an open can make a service fund (V-23), and completions (C.11).
2. `machc`: every block of Sky1 is claimed (`kernel/06`). Its classes are written out from their specs, and their offsets are checked against them. Sky1 has a kernel manifest, checked twice (`kernel/06`). Left: the other two chips, and in the manifest budgets and images.
3. `qk-core`: booted on QEMU on AArch64 and RISC-V 64 (V-37), sharing a CPU between hostile programs in isolation (`kernel/09`). The object graph is in, and IPC has a state-space search. Next, grants of Signals and WaitSets, then blocking `recv` with a direct switch (Q-7).
4. The address-space group (Q-15 to Q-18), with Q-12 and Q-14, for M2.
5. Q-13's design and checker.
