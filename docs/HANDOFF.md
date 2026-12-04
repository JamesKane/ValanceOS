# Handoff

Written 2026-12-03, with the change that fixes what a comparison with `../cortland` found
in the kernel and its tests, which follows commit `e942a54`. Read this
first, then `docs/kernel/09-qk.md`. This describes one moment: if it disagrees with the
code or `git log`, they win.

## Where it stands

Valance OS merges the qOS kernel design with CDS, implemented in modern C23 (`-std=c23`,
V-27). `origin` is on GitHub. When this was written, local `main` was ahead of it: check
`git status` rather than assume anything is pushed.

| Piece | State |
|---|---|
| `lib/vcore`: wire, deposits, session state machine, timers | Tested on host (`make test`). Sessions are searched, with seeded flaws |
| `tools/machc`, `machine/`: Sky1, virt, K3, Q8B descriptions | Sky1 and virt complete, emitting C23 manifests. Q8B and K3 unfinished |
| `runtime/bootimage`, `runtime/handoff`, `runtime/manifest`, `boot/loader` | Boots on real UEFI firmware under QEMU, AArch64 and RISC-V 64 (`make test-boot`, `make test-boot-rv64`) |
| `kernel/qk-core`: frames, tables, loader, run queue, domains, IPC, leases | Tested on host, with seeded flaws. Domains and IPC are searched, leases are scripted |
| `kernel/qk-arch-aarch64` | Runs 31 EL0 programs under QEMU, most of them hostile (`make test-kernel`) |
| `kernel/qk-arch-riscv64` | Runs 29 U-mode programs under QEMU (`make test-kernel-rv64`). Added to hold the architecture seam, `qk-core/qk_arch.h` (V-37) |

The object graph is in (`9eb4da6`): domains with budgets and kill, calls with gifts,
Signals, WaitSets, and leases. The kernel has run on no board. `kernel/09` lists every gap.

Since the rewrite the tree was reviewed end to end. What that changed, in order:

- `5e4a2a4`, `80fa499`: the workspace. A compile database, strict warnings under
  `-Werror`, `.clang-format` fitted to the code and checked by `make test`.
- `6a61557` to `178a5d4`: defects found in review, in the kernel's teardown and waits,
  `manifest_validate`, `vcore`, `machc` and `vimage`.
- `f243fe7`, `d8c6445`: the capability model below (V-28).
- `aa7f6ce`: no POSIX layer and no Mesa (V-29, V-31, V-35).
- `e468749` to `588ab32`: RISC-V 64 and the architecture seam (V-37), then review fixes.
- `e6b8a27` to `304ecf9`: sanitizer and QEMU exit fixes, and self-tests, seeded flaws and
  debug hooks taken out of release kernels.
- `6cbdea8`: the docs brought up to the RISC-V port and the C23 tree.
- `839dea5`: the IPC state-space search. No kernel source changed.
- `7159385`: the session state-space search, and the fix for what it found. `destroy` and
  `fail`, refused for a full queue, had already changed the session.
- `25129bc`: overflow keeps what makes or ends an object (V-38).
- `e942a54`: the header marks creations, and a request on a refused object gets the
  creation's reason (V-39, V-40). The wire format changed.
- The commit that carries this note: loaded text is synced for instruction fetch, slot
  arguments above 32 bits are refused, leases refuse the wrong domain under test, the
  register probes go by the kernel's count of slices, and the release kernels boot.

## Check it still works

From the repository root, before changing anything:

    make test          # host tests, seeded flaws, machc's descriptions, format-check
    make test-boot     # python3 -I boot/run.py -> wrong: 0
    make test-kernel   # python3 -I kernel/run.py -> wrong: 0 at EL1, EL2 with and without VHE
    make test-boot-rv64    # -> wrong: 0
    make test-kernel-rv64  # -> wrong: 0 in S-mode

**Measured** on 2026-12-03, with this note's change: all five pass. `make test` has
domains 9 of 9 seeded flaws, IPC 26 of 26, leases 20 of 20, sessions 34 of 34, `machc` 43
descriptions refused for the right reason plus 10 malformed and 1 sound. The
firmware is `/usr/share/edk2/aarch64/QEMU_EFI.fd`, and for RISC-V
`/usr/share/edk2/riscv/RISCV_VIRT_CODE.qcow2` with its `VARS` file.

`make tidy` runs `clang-tidy` and isn't part of `make test`: it reports 33 warnings, none
looked at one by one. `make compdb` rewrites `compile_commands.json` for `clangd`. Use
`/usr/bin/clang` and its tools (23): the `clang` first on `PATH` here is an older one
from a Swift toolchain.

## How capabilities work now

**Decided (V-28).** A capability is the only authority. No object records an owner.

- An Endpoint is served by whoever holds its one server capability, and a WaitSet wakes
  whoever is asleep on it. Both can be given away in a call or a reply.
- An object is freed with the capability that stands for it: an Endpoint's server
  capability, a Signal's, a WaitSet's. Client and raiser capabilities to it go stale, and
  a call on one is refused.
- Callers are served first come, first served. The queue runs through per-domain links,
  because a domain makes one call at a time.
- A source keeps a reference to its one watcher. A second watcher is refused.
- A server can watch its own Endpoint for calls: `QK_WATCH_CALLS`, bit 31 of the source
  slot in `watch`. Without it the watch is for the last sender going.
- Generations are 32 bits. A domain or object slot at its last one is retired.
- Only pages the loader mapped are given back when a domain ends. They carry a software
  bit in the entry. A device window is mapped for EL0 and never freed.

## Next

**Recommended order.** Nobody has decided this, so change it if reading the code says so.

Against the roadmap, M2's boot item is done and M1 has met none of its exit criteria
(AC-18, AC-20, AC-27). The session checker, one of M1's items, is done. So next is the
Store's commit core with its checker, simulator and fuzzer (AC-18, `docs/05-storage.md`):
nothing of it is written in C. Items 1 to 3 below, the kernel's own order, come after.

1. **Let the manifest grant a Signal and a WaitSet,** and add probes that block on one.
   Nothing under QEMU waits, gives a capability away, or watches for calls today, so
   those paths are only tested on the host.
2. **Then block in `recv` and switch straight to a parked server** (Q-7). The queue and
   the wake are constant time now, which is what that needed. Extend the shapes in
   `test_ipc.c` with it.
3. **Lease deadlines.** `qk_lease_expire` has no caller: a lease has no deadline field and
   no call asks for a revoke. This needs a design, not wiring. `test_lease.c` is still
   scripted, and wants the same search as IPC before the work.

Smaller, and open:

- `vc_deposits_expire` drops what expired without handing its capabilities back.
- `vcore` uses libc (`calloc`, `memcpy`), and `link.rs` and `wait.rs` were not ported.
- `machc`'s report says less than the Rust tool's did, and a `for` range takes decimal only.
- `MDCR_EL2` and `PMUSERENR_EL0` are left as firmware set them.

## Waiting on the owner

- **Open: a watch outlives the move of its capability** (V-41). **Measured.** A sleeper
  can be left for good. The default is to end the watch with one last wake.
- **Open: two peers that each hold a refusal stop for good** (V-40). **Measured.** It
  takes both sides refusing while their queues are full. Not designed; `14`, known gaps.
- **Open: a creation under a destroyed object** is discarded with no notice (V-39). The
  default stands unless a reason constant is wanted on the wire.
- **V-30, V-36, open:** raised by two rulings of 2026-12-03: no POSIX layer, with a native
  C toolchain in its place (V-29, O-5 revised), and no Mesa, with a Vulkan-compliant GPU stack
  written from scratch (V-31, V-35). Open are what C library the toolchain ships, and
  which Vulkan version and how conformance is tested. `docs/12-toolchain.md` is rewritten.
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
- **Commit only when asked**, one change per request, ending with a `Co-Authored-By` line
  naming the model that did the work.
- **Claims are tagged** Measured, Decided, Open or From memory, in short plain prose.
  Decisions get a V-number with a default.
- **A clean result is suspect until seeded flaws fail.** Seeded flaws in the kernel core
  and in `vcore`'s sessions are verified externally by `tools/check_flaws.py` (run by
  `make test`) rather than living inline in production sources. Where a suite has a
  search, only the search's report counts as a catch.
- **`make test` must pass, format and all.** Run `make format` before it.

## What bit us

- **Run state-space checkers under `ulimit -v`** with a budget in the binary that reports
  INCOMPLETE. One took 42 GB in two minutes and the OS killed the session.
- **An audit must be shown able to fail.** The first one in `test_ipc.c` couldn't: restore
  zeroed the very fields it was meant to miss.
- **Don't drop a refused action from a search.** Hold it to "nothing changed". The Rust
  session checker threw the state away, which is where the `destroy` defect would have
  shown.
- **A property no flaw has fired has shown nothing either.** `docs/03-core-library.md`
  lists the session search's.
- **Run mutants on a passing baseline,** and on a copy of the tree, so nothing is edited
  under them.
- **A new test that passes first time has shown nothing.** Break the code it guards and
  watch it fail. Six mutants of the capability work survived their first run: five needed
  a test, and one was a line that did nothing.
- **Don't kill by `pkill -f` with a pattern in your own command.** It kills your shell.
- **Soak timing work with every host core busy.** Idle runs hid a flaw that failed 16 of
  30 runs under load. For example:
  `for i in $(seq $(nproc)); do (while :; do :; done) & done`, and kill them afterwards.
- **A guest can't tell a host stall from a preemption.** Use the kernel's own counts. Two
  probes still didn't, until a loaded soak failed them.
- **Firmware hides setup code.** `qk-debug` / `qk-rv64-debug` (`QK_DEBUG`, built via
  `kernel/qk-arch-*/debug.c` and used by `kernel/run.py`) spoil firmware-initialized state
  before kernel init. Add to `qk_arch_debug_spoil_irq` when the kernel takes over anything
  else firmware set up.
- **WaitSet wakes are edges.** Take with `try_recv` until there is nothing.
- **Close a dying domain's capabilities before its table is wiped.** `qk_ipc_reap` does
  both in order. Calling `qk_domains_advance` alone loses the sender counts.
- **Update both `WANT` lists in `kernel/run.py`, `machine/virt.mach`,
  `machine/virt_rv64.mach`, and `SPIN_SLOT` and `CALL_SPIN_SLOT` in `probe.c` together**
  when adding a probe. In a release boot root kills those two by slot. Numbers in `user/probe/probe.c`'s `unknown_call` list must stay unused calls.
- **gcc here has no libasan.** Sanitizer runs use `/usr/bin/clang`, and `vcore`'s limits
  test needs `ASAN_OPTIONS=allocator_may_return_null=1`.

## Known soft spots

- **Seen once:** with every host core busy, RISC-V's `panic_after_paging` printed its
  panic and QEMU exited 0. 63 further boots of it, with and without this note's change,
  all exited 3. **From reading the code:** the debug exit writes QEMU's test finisher and
  goes on to ask SBI for a shutdown, and the second may win.
- An SError from a program panics the kernel (`14`, known gaps).
- The cache maintenance after loading has run on no hardware.
- RISC-V has no `WFI` probe, and its timebase is a constant 10 MHz in `arch.c`.
- The session search's peers are honest. `tests/session.rs`'s lying peer and multi-cell
  messages went with the Rust, and nothing replaced them.
- **`docs/evidence/kernel/mutants.py` is stale.** It edits Rust files that are gone, so
  the 75 of 80 it once measured says nothing about the C. Port it or retire it.
- Not exercised by any test: wait deadlines, root's wakeups at exit, the floor check at
  boot, and the EL2 identification registers.
- A call at the head of the queue whose gift doesn't fit the server's table holds up those
  behind it until the server makes room.
- The redistributor walk has only found the first frame. Check it first on a board.
- Cache cleaning at handoff is unverified: QEMU has no caches.
- Every switch copies the whole frame and flushes the whole TLB. There are no ASIDs.
- Both of Sky1's quiet proofs rest on inference.
