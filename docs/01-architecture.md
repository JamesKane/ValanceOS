# 01. Architecture

Status: draft 1, 2026-12-03. Updated for the C23 implementation, and for O-5 as revised: no POSIX layer, a native toolchain. qOS is merged ([02](02-kernel-contract.md)).

## The system on one page

```text
 ┌───────────────────────────────────────────────────────────────────────────┐
 │ Applications                     Toolchain                                │
 │ native, on vl::* and vcore       compiler, assembler, linker, debugger    │
 │                                  native, on vcore                   (12)  │
 ├───────────────────────────────────────────────────────────────────────────┤
 │ SDK  vl::ui draw gpu text window audio media                        (07)  │
 ├───────────────────────────────────────────────────────────────────────────┤
 │ Core library  vcore: text, mem, session, wait, spawn, ns, store, net (03) │
 ├──────────────────────────────┬────────────────────────────────────────────┤
 │ Desktop (CDS, 11)            │ System services (09)                       │
 │ Session Authority            │ root supervisor · device manager           │
 │ Scene Core · Renderer        │ packages · keys · time · settings          │
 │ Scanout · Input Arbiter      │ flight recorder · audio · power policy     │
 │ Window Manager · Shell       │ rc, text windows, plumber            (08)  │
 ├──────────────────────────────┴───────────────┬────────────────────────────┤
 │ Storage: the Store                     (05)  │ Network: netd, resolved(06)│
 ├──────────────────────────────────────────────┴────────────────────────────┤
 │ Drivers: block, net, USB, GPU, display, audio     (qOS shape, C23)        │
 │ Supply server · AML interpreter                                           │
 ├───────────────────────────────────────────────────────────────────────────┤
 │ runtime (bootimage, handoff, manifest) · generated manifests (machc)      │
 ├───────────────────────────────────────────────────────────────────────────┤
 │ Kernel: qk-core, qk-arch   twelve objects, about twenty-five calls   (02) │
 ├───────────────────────────────────────────────────────────────────────────┤
 │ Firmware and foreign processors: claims, never facts                      │
 └───────────────────────────────────────────────────────────────────────────┘
```

Everything above the kernel is a domain, and every line between boxes is a session or a capability.

## What each source contributes

| Layer | Direction from | State |
|---|---|---|
| Kernel, drivers, supply | qOS | Merged as [`kernel/`](kernel/README.md). No kernel exists yet |
| Machine description, generated types | qOS | `machc` works on partial descriptions of three chips |
| Display, input, windows, capture, trust split | desktop (CDS) | Ported as [11](11-display-system.md) |
| Session protocol | desktop (CDS §6), promoted here | Ported |
| Core library, Store, network, SDK, command environment, services, toolchain | New here | Draft 0, drawing on sibling projects. The shim is retired ([04](04-posix-shim.md)) |

## Where the sources meet, and where they disagree

The merge isn't only stacking. These are the conflicts found, and how each is resolved.

| Conflict | Resolution |
|---|---|
| CDS "uses Vulkan" against O-8 "reject Vulkan's verbosity" | No conflict once the layers are separate. Vulkan is the driver interface, used by the Renderer and `vl::gpu`. Application developers see `vl::draw` and `vl::gpu`. Raw Vulkan stays as an escape (U.10) |
| CDS 1.3 rejects file descriptors and Unix sockets, while O-5 once needed them | Gone with the shim. They exist nowhere (O-5 revised, V-29) |
| CDS 1.3 rejects well-known paths as authority, while Plan 9's `/net` and `/bin` are well-known paths | Names are per-domain and confer nothing. A shared spelling is a convention in each domain's table (R.15) |
| CDS §6 typed sessions against Plan 9's "everything is a file" | Typed sessions are the mechanism, with an optional tree projection (V-2, closed) |
| qOS 03: no third-party code in kernel, while O-9 permits shallow libraries | Both hold, in different tiers: none in the kernel, audited ones above ([10](10-dependency-policy.md)) |
| O-9 against O-5: ported compilers can't pass any dependency budget | Gone. The toolchain is first-party and counts as our own code ([12](12-toolchain.md), T.25). V-1 is superseded |
| CDS 8.28: Mesa as "the one large C dependency" | Overridden by the owner: the GPU stack is written from scratch (V-31) |
| Mesa needs a C library, threads and dynamic loading, and there is no `vlibc` | No Mesa. Vulkan, the driver and the shader compiler are first-party, on `vcore` (V-31) |
| CDS 4.1: Session Authority spawns, while rc spawns too | Spawn is a capability, and it attenuates. Session Authority spawns applications with identity. rc spawns children from its own authority (G.6) |
| Only a parent can kill, while CDS and G.1 assume supervisors can | Supervisors MUST be parents, which needs the manifest to state a parent for each domain (Q-25) |
| CDS §4 assumes system services exist, and qOS's boot manifest assumes a static set | Static fabric comes from the manifest, discovered devices from the device manager (G.8) |
| qOS's Frame Pool, a display-only idea | Generalised to block and packet pools (A.12) |
| qOS "one driver, one domain" against K3's page groups | Stands as qOS 05 has it. The generator rejects a split |

## Domains

- **A.1** Every component above the kernel MUST be a Domain with a declared set of capabilities. A component's reach is what its manifest grants, and nothing else.
- **A.2** A component MUST state: what it trusts, its failure behaviour (CDS 16.13), what's charged to whom (CDS 5.11), and its hardware/assembly boundary.

### Trust map

| Component | Low-level / asm | Third-party | Trusted for | If it dies |
|---|---|---|---|---|
| Kernel | `qk-arch` only | None | Everything | Machine stops |
| Supply server, AML | None | None to tier 1 | Availability, no-SError | Machine stops, or supplies stay as they are |
| Root supervisor | None | None | Availability | Machine stops |
| Key service | None | Crypto | Secrets | Session locks |
| Session Authority | None | Tier 1 | Identity, grants | Session ends (CDS level 5) |
| Store | None | Tier 1 | Client data | Clients reconnect ([05](05-storage.md)) |
| `netd` | None | Tier 1 | Availability; sees only ciphertext | Connections fail |
| Scene Core | None | Tier 1 | Input routing, focus | Clients reconnect (CDS level 3) |
| Renderer | Named modules | None: first-party Vulkan (V-31) | Pixels only | Short glitch (CDS level 1) |
| Device drivers | MMIO helpers | Tier 1 | Rule 9: authority over their Master | Restart. Trusted base where unconfined |
| GPU service | Named modules | Firmware blob only (X.15) | Rule 9 | All contexts lost (CDS level 4b) |
| Applications | Their choice | Their choice | Nothing | Nothing else notices |

The trusted base varies by board (CDS "Trust limits by board"). The build MUST generate this table per board from the machine description (qOS rule 9), because the honest answer on K3 is that every DMA-capable driver is in it.

## Capabilities

- **A.3** There is one authority model from silicon to desktop. Kernel objects are capabilities. Service objects, such as a Grant, a Store object or a network grant, are objects inside a service, reached through a session (CDS 3.7).
- **A.4** Service-level revocation fails the object with a typed `Revoked` (CDS 5.9). No general kernel revocation is required.
- **A.5** Capabilities enter a program in exactly three ways: the start record, a reply on a session, or a powerbox. There's no fourth way, and no lookup by name outside the program's own namespace.
- **A.6** Grants (CDS 5.6) are the general form for standing authority: subject, capability, selector, lifetime and origin. Display capture, network, file and audio access use the one mechanism, stored by Session Authority, and are shown to the user in one place.

## Sessions: one protocol

CDS §6 was written for display, but nothing in it is about pixels. It solves flow control, error scope, lifetimes, versioning and capability passing. The Store, `netd`, audio and everything else have the same needs, so it becomes the system's protocol. This is the largest single piece of leverage in the merge.

- **A.7** Every service interface MUST be a session as defined in CDS §6: a pair of bounded Rings, a Signal each way, and a badged Endpoint for capability deposit and death notice.
- **A.8** Hot paths MUST NOT use `call` (CDS 3.1). `call` is for capability deposit and rare control.
- **A.9** CDS 6.1 to 6.28 apply to all services, implemented once in `lib/vcore`. Interfaces are defined in C23 headers with explicit opcodes and wire structs (CDS 6.21). There's no IDL, no XML, no D-Bus and no message broker. Event classes (Reliable, State, Accumulate), the two error tiers, 64-bit IDs and present-credit-style flow control are all general.
- **A.10** Every interface declares a state machine, its errors, and its behaviour across a service restart (CDS 16.13).
- **A.11** Two domains that want to talk must be connected by something that holds capabilities to both. There's no global registry. Session Authority and the root supervisor do the introducing, through the start record and grants.

## Pools: one data path

Three subsystems independently arrive at the same shape for bulk data. It's worth building once.

| | Frames (CDS §8) | Blocks ([05](05-storage.md)) | Packets ([06](06-network.md)) |
|---|---|---|---|
| Memory | Frame Pool | Block buffers | Packet pool |
| Masters | GPU, DPU | NVMe, SD | NIC |
| Per-item ownership | Timelines | Ring descriptors | Ring descriptors |
| Per-item kernel calls | None (AC-12) | None | None |
| Teardown | Quiet, per Master | Same | Same |

- **A.12** Bulk data MUST move through **pools**: Memory shared by several parties and Masters, set up once off the fast path, with ownership of each item carried by a user protocol. The fast path MUST NOT call `lend`, `retire`, `map` or `unmap`. The kernel's only promise is that pages outlive every Master that can reach them (qOS 04). All three subsystems rest on the Frame Pool's result in the lease checker (AC-15), which holds with `lent` as a set, on one Memory. Per-Master rights aren't modelled, and two pools at once outgrew the checker.
- **A.13** Anything read from a pool that another agent can write MUST be copied out, then validated (qOS's rule, CDS 19.7).

## Failure

- **A.14** A service failure MUST leave clients with a typed error or a transparent recovery, never undefined state. `vcore` provides reconnection once for all clients (the CDS 16.6 pattern), with interfaces marking what can be replayed.
- **A.15** Restart order is the supervisor's job (G.1). Services MUST tolerate a peer's absence at startup.

## Repository layout

```text
 Valance-OS/
   docs/                  these documents
     kernel/              qOS documents, after the merge
     research/            evidence for decisions
     evidence/            measurements with their scripts
   kernel/                qk-core, qk-arch-*
   runtime/               bootimage, handoff, manifest (freestanding C23)
   tools/                 machc, vimage, import_maps.py
   lib/                   vcore (wire, deposits, session, timers), vl-*
   services/              supervisor, store, netd, authority, ...
   drivers/               nvme, virtio-*, xhci, linlon, ...
   desktop/               scene-core, renderer, scanout, wm, shell
   cmd/                   rc, and base commands
   toolchain/             compiler, assembler, linker, make, debugger (12)
   third_party/           vendored and recorded (X.6, X.7)
   experiments/           qOS's, and new checkers
```

- **A.16** One `Makefile` for first-party C23 code, with no network or package-registry access in the build (X.6).
- **A.17** Kernel, bootloader, runtime, and services build on stock GCC 16 / Clang 23 (`-std=c23`) with `ld.lld` and `lld-link` for `aarch64-none-elf` and `aarch64-unknown-windows` (UEFI). This is the bootstrap lane. The native toolchain builds the same tree later, and nothing needs a POSIX libc ([12](12-toolchain.md)).
- **A.18** Modules are host-testable by default: logic sits behind an ops-struct interface (`QkPhys`, `VcCells`) with hardware or kernel injected. It's how `qk-core`, `bootimage`, `handoff`, and `vcore` work, and it's what makes host fuzzing and state-space checking fast.

## Verification approach

qOS's strongest idea is applied across the system.

| Subject | Check | Clause |
|---|---|---|
| Lease protocol | Exhaustive state exploration, seeded flaws | qOS 04 |
| Frame Pools | Same, extended | AC-15 |
| Domains, budgets, kill | Same | `check-domains` |
| Machine descriptions | `machc`'s checks, with rejected controls | `kernel/06` |
| Store commit | Exhaustive crash states, seeded flaws | S.36 |
| TCP | Deterministic simulator, differential captures | N.15 |
| Calls, the wait | Exhaustive state exploration, seeded flaws | `kernel/qk-core/test_ipc.c` |
| A Link's handshake | Exhaustive on a model, with store buffers | `check-link` |
| Session protocol above that | Host unit tests (`lib/vcore/test_vcore.c`) and historical `session-check` | `lib/vcore/test_vcore.c` |
| Compile-time rules | `// @bad` and `// @ok` compile-fail cases at release opt level | qOS 03 |
| Dependency budget | `vaudit` | X.16 |
| Native compiler | Self-build fixed point with a seeded miscompilation, and a differential build against stock compilers | T.26 |

- **A.19** A safety check MUST be shown able to fail: each safeguard is removed, and the check must catch it. A property that has never fired may be vacuous. qOS found real bugs this way, in the model, in its properties and in the checker.

## Open

See [14](14-decisions.md). The largest architectural unknowns are carried from the sources:

- The Scene Core and Renderer split's cost (CDS D-4).
- Whether qOS's single lock lasts.
- What sessions cost on real hardware. They run on a fake kernel so far.
- Whether a small team can write what [10](10-dependency-policy.md) implies.
