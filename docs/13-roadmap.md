# 13. Roadmap

Status: draft 0, 2026-11-05. An order of work, without dates. Effort isn't estimated, because nothing has been built that could calibrate it.

## Ordering principles

1. **Risks first.** Reach the things most likely to break the design while it can still change: pools (AC-15), the Scene Core and Renderer hop (AC-2), the commit protocol, real hardware. CDS §22: the field's largest failures came from deferring the GPU.
2. **Host first.** Build logic behind traits, test it on Linux, and boot it later. This is how `qk-core` and `sys/tcp` work, and most of M1 doesn't wait for a kernel.
3. **Text before pixels, pixels before GPU.** Each gives a usable system at every step, and each is a fallback for the next.
4. **Don't wait for qOS.** Everything in M1 needs only `vcore`'s interface and a fake kernel, as `sim_hw.rs` shows.

## Dependency sketch

```text
 M0 specs, interface ───┬─▶ M2 QEMU boot ─▶ M3 Store+net ─▶ M4 pixels ─▶ M5 hosted ─▶ M6 Vulkan ─▶ M7 boards+dev day ─▶ M8 desktop
                        │
 M1 host core ──────────┘
 (starts now)
```

## Milestones

### M0: Specifications

This set of documents, then the merge.

- Owner rulings on [14](14-decisions.md), at least V-3 and V-7. V-1, V-2, V-5 and V-20 are closed.
- qOS merge: done, 2026-11-05 ([02](02-kernel-contract.md)).
- The kernel interface that sessions need: done, 2026-11-05 (Q-3, Q-4, Q-5, Q-24, Q-25).

**Done when:** no blocking V-number is open.

### M1: Host core

No kernel required. Everything runs on Linux under `cargo test`.

- `vcore` with a fake kernel: text, mem, session, wait. `sim_kernel.rs` is the start of that fake kernel.
- Session protocol, with `#[interface]`, and a state-machine checker.
- `rc` as a language.
- Store core: segments, tree, commit, with the commit checker (AC-18), device simulator and fuzzer.
- `netd` core: lift `sys/tcp`, simulated network (AC-20).
- `vaudit` (AC-27).
- `machc`: the rest of Sky1's description, then the kernel manifest (`kernel/06`).

**Done when:** AC-18, AC-20 and AC-27 pass.

### M2: QEMU boot

- `qk-core` and `qk-arch` boot on QEMU `virt`, from qOS's plan.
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

### M5: Hosted

- `vlibc`, ELF loader, `std` port, libc++.
- Cross-build rustc, clang, lld. Run them in QEMU.

Mesa needs threads, a libc and `dlopen`, so this has to precede M6. It's why the shim comes before the GPU, against the instinct to leave compatibility until late.

**Done when:** rustc compiles a crate with proc macros on Valance (AC-23 partly).

### M6: Vulkan

CDS §22 steps 3 to 6.

- Mesa on Valance, lavapipe first, and WSI layer (CDS 8.14).
- Memory timelines, Frame Pools, the Renderer as a separate domain.
- Measure AC-2 **now**: this decides CDS D-4.
- Resilience tests AC-3 to AC-8.
- `vl::gpu`, and the triangle budget (AC-21).

**Done when:** a Vulkan client runs through the Renderer, the kill tests pass, and AC-2 is decided either way.

### M7: Real boards and a developer's day

- Sky1: supply server, AML, UEFI boot, SD, NVMe, RTL8125, USB, Linlon-D6 with a CPU-drawn frame, then G720 and Frame Pools.
- Q8B after that.
- Native editor, version control, plumber, debug front end. The tools that replace what O-10 takes away.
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
| AC-17 | Self-hosting | System lane rebuilt on Valance, bit-identical to the cross-build |
| AC-18 | Commit safety | Checker explores all crash states of a small volume, with every safeguard shown caught |
| AC-19 | Write amplification | Store-level amplification at or under 2.0 on a recorded desktop trace, per device profile |
| AC-20 | Network hostility | Simulator with loss, reordering and hostile packets, plus fuzzing, with no panic or unbounded memory |
| AC-21 | SDK budgets | Each program in [07](07-sdk.md) in CI, at or under budget |
| AC-22 | Shim containment | No first-party binary links `vlibc`, except the named Mesa profile. Symbols match the list. Guests can't exceed native capability |
| AC-23 | Guest confinement | A hostile proc macro given only a project directory reaches nothing else |
| AC-24 | Terminal audit | No escape or control sequence in text-window output has any effect, and a fuzz run shows no state change. No pty symbol is present |
| AC-25 | Debugging | Stock LLDB, from the host, stops, steps and inspects a Valance program, and opens a crash record |
| AC-26 | Power loss | Rig test: 1,000 cuts on each tested SD and NVMe device, with every mount clean and showing a committed prefix |
| AC-27 | Dependency gate | `vaudit` fails on each seeded violation: over-budget crate, unrecorded build script, changed hash |
| AC-28 | Boot to greeter | Reaches the greeter with no GPU stack, from the verified boot image |
| AC-29 | Store under rustc | A full `cargo build` of a large workspace works, with incremental rebuilds correct |
| AC-30 | Availability | Killing the Store, `netd` or a driver under load leaves no client in undefined state |

## What isn't scheduled

Wi-Fi (V-14), a web engine (V-12), Bluetooth, printing, cameras, the NPU, the VPU, multi-user, virtualisation, K3 beyond paper.

## Biggest schedule risks

| Risk | Why |
|---|---|
| The toolkit (`vl::ui`) | No Rust toolkit passes policy. It's multi-year work anywhere |
| Mesa on Valance | A big C program, needing a custom Rust GPU service and firmware on a new OS |
| Kernel interface cost | Sessions work on a fake kernel, unpriced. M2 is the first real number |
| The dependency rule's total cost | [10](10-dependency-policy.md) shows we write DNS, HTTP/2, QUIC and a toolkit ourselves |
| Sky1's bus surviving aborts | Open in qOS. If it doesn't, Leases need rethinking there |
