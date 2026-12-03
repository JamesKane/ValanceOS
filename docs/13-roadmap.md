# 13. Roadmap

Status: draft 1, 2026-12-03. M5 and the acceptance criteria are updated for O-5 as revised: no POSIX layer, a native toolchain. M1, M2 and AC-27 are updated for the move to C23 (V-27) and the RISC-V 64 port (V-37). An order of work, without dates. Effort isn't estimated, because nothing has been built that could calibrate it.

## Ordering principles

1. **Risks first.** Reach the things most likely to break the design while it can still change: pools (AC-15), the Scene Core and Renderer hop (AC-2), the commit protocol, real hardware. CDS §22: the field's largest failures came from deferring the GPU.
2. **Host first.** Put logic behind a seam, such as a struct of operations (A.18), test it on Linux, and boot it later. This is how `qk-core` and `vcore` work, and most of M1 doesn't wait for a kernel.
3. **Text before pixels, pixels before GPU.** Each gives a usable system at every step, and each is a fallback for the next.
4. **Don't wait for the kernel.** Everything in M1 needs only `vcore`'s interface and a fake kernel, as `experiments/shape/sim_hw.rs` showed in Rust. In C, `test_vcore.c` so far fakes only a pair of rings in memory.

## Dependency sketch

```text
 M0 specs, interface ───┬─▶ M2 QEMU boot ─▶ M3 Store+net ─▶ M4 pixels ─▶ M5 native ─▶ M6 Vulkan ─▶ M7 boards+dev day ─▶ M8 desktop
                        │
 M1 host core ──────────┘
 (starts now)
```

## Milestones

### M0: Specifications

This set of documents, then the merge.

- Owner rulings on [14](14-decisions.md). V-2, V-3 and V-5 are closed. V-29 (no POSIX layer) retired V-1 and V-7, and V-31 replaced Mesa with a first-party GPU stack. V-30 is wanted before the toolchain's library is written.
- qOS merge: done, 2026-11-05 ([02](02-kernel-contract.md)).
- The kernel interface that sessions need: done, 2026-11-05 (Q-3, Q-4, Q-5, Q-24, Q-25).

**Done when:** no blocking V-number is open.

### M1: Host core

No kernel required. Everything runs on Linux under `make test`.

**Where it stands (2026-12-03):** the `vcore` state machines and `machc` for Sky1 and `virt` are in C23 and tested, and `session.c` has a state-space checker (`lib/vcore/test_session.c`, limits in [14](14-decisions.md)). `rc`, the Store core, `netd`, `vaudit` and the compiler count aren't started in C, so none of AC-18, AC-20 and AC-27 passes.

- `vcore` state machines (`wire`, `deposits`, `session`, `timers`) with host unit tests.
- Session protocol with C23 wire headers and a state-machine checker.
- `rc` as a language.
- Store core: segments, tree, commit, with the commit checker (AC-18), device simulator and fuzzer.
- `netd` core: port AbyssBSD-Rust's `sys/tcp` to C23, with its simulated network (AC-20, [06](06-network.md)).
- `vaudit` (AC-27). X.1 to X.7 and X.16 in [10](10-dependency-policy.md) still count crates, and need restating for C first.
- `machc`: the rest of Sky1's description, then the kernel manifest (`kernel/06`).
- The native toolchain may start here: it is a host-testable program (T.21), and the count of what the tree asks of a compiler ([12](12-toolchain.md), "Open") needs no kernel.

**Done when:** AC-18, AC-20 and AC-27 pass.

### M2: QEMU boot

- `qk-core` and its `qk-arch` backends boot on QEMU `virt`, AArch64 and RISC-V 64 (V-37). **Done** as a slice of `qk-core` ([kernel/09](kernel/09-qk.md)). The rest of this list isn't started.
- Root supervisor, spawn, namespaces, notes.
- `rc` on the serial console (R.24).
- `debugd` (T.10): debug from the host from here on.
- The Debug right, faults and address-space control (Q-12, Q-14, Q-16, Q-17, Q-18).

**Done when:** `rc` runs on the serial console, pipelines work, and host LLDB can attach to a running program.

### M3: Storage and network

- Device manager, virtio-blk, virtio-net, the Store on a real block device.
- `netd`, `resolved`, `netcfg`, `cpu` with Noise (R.21).
- Pager (Q-13).

**Done when:** a developer reaches a QEMU guest with `cpu` from Linux, files survive a killed QEMU, and the Store restarts under load.

### M4: Pixels

- Scene Core, Scanout on virtio-gpu's 2D path, Session Authority, Input Arbiter, Window Manager, in CPU rendering.
- `vl::window`, `vl::draw` on the CPU, `vl::text`.
- **Text windows.** rc in a window (R.1).

**Done when:** rc runs in a window with a keyboard and mouse, and Scene Core can be killed and recover (AC-6).

### M5: Native toolchain

There is no hosted personality to build (O-5). This milestone is the toolchain of [12](12-toolchain.md) instead.

- Compiler, assembler, linker and librarian for AArch64, on the host first (T.21), with the self-build fixed point (T.26).
- Support library, once V-30 is ruled.
- The same tools running on Valance in QEMU, confined (T.27).
- RISC-V 64 code generation follows AArch64. The kernel already runs on both (V-37).

Mesa needed the shim's C library, threads and `dlopen`, which is why this milestone sat before M6. Mesa is gone too (V-31). The order still holds for a new reason: the first-party GPU stack includes a shader compiler, and it is built with this toolchain.

**Done when:** the native compiler, on Valance in QEMU, compiles and links a C23 program that runs, and its output matches the host's byte for byte (AC-23, and AC-17 in part).

### M6: Vulkan

CDS §22 steps 3 to 6.

- A first-party, Vulkan-compliant implementation (V-31, V-35), so that existing graphics code isn't rewritten, to the version V-36 settles: a CPU rasteriser first, which is what runs under QEMU and stands where lavapipe did, then the Mali driver and its shader compiler in M7. WSI is part of it, not a layer beside a foreign driver.
- Memory timelines, Frame Pools, the Renderer as a separate domain.
- Measure AC-2 **now**: this decides CDS D-4.
- Resilience tests AC-3 to AC-8.
- `vl::gpu`, and the triangle budget (AC-21).

**Done when:** a Vulkan client runs through the Renderer, the kill tests pass, and AC-2 is decided either way.

### M7: Real boards and a developer's day

- Sky1: supply server, AML, UEFI boot, SD, NVMe, RTL8125, USB, Linlon-D6 with a CPU-drawn frame, then G720 and Frame Pools.
- Q8B after that.
- Native editor, version control, plumber, and the native debugger (T.14). The tools that replace what O-10 and O-5 take away.
- AC-17 self-hosting.

**Done when:** a developer works a full day on a Sky1 board, in Valance, on Valance.

### M8: The desktop

- `vl::ui`, accessibility with real users (AC-9), IME, clipboard, capture, remote.
- Audio. Packages and update. Key service with disk encryption.
- Wayland bridge, in parallel from M6 (CDS §22).
- SDK documentation and reference applications.

**Done when:** Desktop Profile 1 conformance (CDS 18.1) passes.

## Acceptance criteria

CDS §20 holds AC-1 to AC-16. These continue that list. Thresholds are *(prov.)*.

| ID | Criterion | Target |
|---|---|---|
| AC-17 | Self-hosting | System lane and toolchain rebuilt on Valance by the native toolchain, bit-identical to the same toolchain's output on the host (T.18) |
| AC-18 | Commit safety | Checker explores all crash states of a small volume, with every safeguard shown caught |
| AC-19 | Write amplification | Store-level amplification at or under 2.0 on a recorded desktop trace, per device profile |
| AC-20 | Network hostility | Simulator with loss, reordering and hostile packets, plus fuzzing, with no panic or unbounded memory |
| AC-21 | SDK budgets | Each program in [07](07-sdk.md) in CI, at or under budget |
| AC-22 | *Retired 2026-12-03.* Shim containment | There is no shim. AC-31 replaces it |
| AC-23 | Build confinement | A hostile build step given only a project directory reaches nothing else (T.27) |
| AC-24 | Terminal audit | No escape or control sequence in text-window output has any effect, and a fuzz run shows no state change. No pty symbol is present |
| AC-25 | Debugging | Stock LLDB, from the host, stops, steps and inspects a Valance program, and opens a crash record |
| AC-26 | Power loss | Rig test: 1,000 cuts on each tested SD and NVMe device, with every mount clean and showing a committed prefix |
| AC-27 | Dependency gate | *Provisional wording for C (V-27), 2026-12-03.* `vaudit` fails on each seeded violation: a dependency over budget (V-5, whose unit for C is still to be restated), third-party code with no record (X.7), a changed hash, a file outside the recorded trim (X.9), a build that reaches the network (X.6) |
| AC-28 | Boot to greeter | Reaches the greeter with no GPU stack, from the verified boot image |
| AC-29 | Store under compiler | A full `make` build of a large C23 workspace works, with incremental rebuilds correct |
| AC-30 | Availability | Killing the Store, `netd` or a driver under load leaves no client in undefined state |
| AC-31 | No POSIX surface | No binary in the image imports or exports a symbol from a checked-in list of POSIX names, with a seeded offender shown caught |
| AC-32 | Compiler fixed point | The native toolchain builds itself twice with identical results, and a seeded miscompilation breaks the comparison (T.26) |
| AC-33 | Vulkan conformance | The first-party implementation passes the conformance tests for the version V-36 names, with the run's limits stated: which driver, and whether on the host or on Valance |

## What isn't scheduled

Wi-Fi (V-14), a web engine (V-12), Bluetooth, printing, cameras, the NPU, the VPU, multi-user, virtualisation, K3 beyond paper.

## Biggest schedule risks

| Risk | Why |
|---|---|
| The toolkit (`vl::ui`) | First-party C23 UI toolkit is multi-year work anywhere |
| The GPU stack | A conformant Vulkan implementation, a Mali driver and a shader compiler, written from scratch (V-31, V-35). Conformance is a far larger target than serving our own Renderer. Mesa's is the product of many years by many people. Nothing here is larger or less certain, and CDS §22 warns against meeting the GPU late |
| The native toolchain | A compiler, assembler, linker, make and debugger, for two architectures, all first-party ([12](12-toolchain.md)) |
| Kernel interface cost | Sessions work on a fake kernel, unpriced. M2 is the first real number |
| The dependency rule's total cost | [10](10-dependency-policy.md) shows we write DNS, HTTP/2, QUIC and a toolkit ourselves |
| Sky1's bus surviving aborts | Open in qOS. If it doesn't, Leases need rethinking there |
