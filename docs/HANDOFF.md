# Handoff

Written 2026-12-03, at commit `938533b` (C23 rewrite). Read this first, then
`docs/kernel/09-qk.md`. This describes one moment: if it disagrees with the code or
`git log`, they win.

## Where it stands

Valance OS merges the qOS kernel design with CDS, implemented in modern C23 (`-std=c23`) after the `../klinux` spikes showed C23 winning on IPC speed, code size, and zero runtime hooks. There's no remote, so nothing has been pushed.

| Piece | State |
|---|---|
| `lib/vcore`: wire, deposits, session state machine, timers | Tested on host (`make test`) |
| `tools/machc`, `machine/`: Sky1, virt, K3 descriptions | Sky1 and virt complete, emitting C23 manifests. Q8B and K3 unfinished |
| `runtime/bootimage`, `runtime/handoff`, `boot/loader` | Boots on real UEFI firmware under QEMU (`make test-boot`) |
| `kernel/qk-core`, `kernel/qk-arch-aarch64` | Shares one CPU between 29 hostile EL0 programs in isolation, under QEMU (`make test-kernel`) |

The kernel has run on no board. It has no object graph, so no capabilities, IPC,
blocking, or a way to end a domain from outside. `kernel/09` lists every gap.

## Check it still works

From the repository root, before changing anything:

    make test                                     # bootimage, handoff, qk-core, vcore, vimage, machc (43/43)
    make test-boot                                # python3 -I boot/run.py -> wrong: 0
    make test-kernel                              # python3 -I kernel/run.py -> wrong: 0, ~10 seconds

Last measured at `938533b`, all passing. The firmware is
`/usr/share/edk2/aarch64/QEMU_EFI.fd`.

## Next: the object graph

Bring the object graph from `experiments/lease` into `qk-core`. This is step 3 of "What's
next for the kernel" in `docs/02-kernel-contract.md`.

**Recommended order.** Nobody has decided this, so change it if reading the code says so.

1. **Domains first:** `experiments/lease/src/domains.rs` (192 lines, budgets, spawn and
   kill). A parent killing a child is what finally ends a spinner, and `stop` can go.
2. **Then the WaitSet and calls:** `src/ipc.rs` (399 lines). Blocking brings an idle
   loop, and `WFI` can stop killing programs.
3. **Then leases:** `src/lib.rs` (507 lines).

`experiments/lease/src/lib.rs` is the historical Rust prototype of the object graph; port it to freestanding C23 in `kernel/qk-core/` using a flat tagged-union arena with `-Wswitch-enum -Werror` and `-fno-jump-tables` (as in `../klinux/spike-c`).

The first thing to prove on a boot: a parent ends a running spinner, its memory comes
back, and a child can't end its parent or a sibling. The manifest's grants are checked
today but not built, so that comes in here too.

## Waiting on the owner

- **V-23, open:** a per-service maximum on what an open can make a service fund.
- **V-24, V-25, V-26:** defaults that stand unless overturned: boot image format, entry
  state, and round robin with a 10 ms slice.

All are in `docs/14-decisions.md`.

## Rules

- **GPL source is never read.** BSD, MIT, public standards and manuals are used directly.
  Check each file's SPDX line. Of `../linux`, only the BSD-3 `arch/arm64/boot/dts/cix/sky1.dtsi`
  is used. Before calling anything unknown, look in BSD and MIT sources and the Chinese
  wall specs: it has usually been there.
- **No 1970s terminal protocols.**
- **Commit only when asked**, one change per request, ending with
  `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.
- **Claims are tagged** Measured, Decided, Open or From memory, in short plain prose.
  Decisions get a V-number with a default.
- **A clean result is suspect until seeded flaws fail.** Evidence lives in `docs/evidence/`.

## What bit us

- **Run state-space checkers under `ulimit -v`** with a budget in the binary that reports
  INCOMPLETE. One took 42 GB in two minutes and the OS killed the session.
- **Run mutants on a passing baseline.** `mutants.py` now refuses otherwise. They edit
  sources in place, so edit nothing while they run.
- **Don't kill by `pkill -f` with a pattern in your own command.** It kills your shell.
- **Soak timing work with every host core busy.** Idle runs hid a flaw that failed 16 of
  30 runs under load. For example:
  `for i in $(seq $(nproc)); do (while :; do :; done) & done`, and kill them afterwards.
- **A guest can't tell a host stall from a preemption.** Use the kernel's own counts.
- **Firmware hides setup code.** `kernel/run.py` builds with `QK_SPOIL` for this. Add to it
  when the kernel takes over anything else firmware set up.
- **WaitSet wakes are edges.** Take with `try_recv` until `None`, and never `recv` on a wake.
- **Update `WANT` in `kernel/run.py` and `machine/virt.mach` together** when adding a
  probe. Numbers in `user/probe/probe.c`'s `unknown_call` list must stay unused calls.

## Known soft spots

- Survivors in `docs/evidence/kernel/mutants.py` each say why they survive. Reread those
  if the code around them changes.
- The redistributor walk has only found the first frame. Check it first on a board.
- Cache cleaning at handoff is unverified: QEMU has no caches.
- `session-check`'s `full` shape doesn't finish, and `check-ipc` doesn't model calls as a
  wait source.
- Both of Sky1's quiet proofs rest on inference.
