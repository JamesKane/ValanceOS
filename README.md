# Valance

An operating system written in modern C23, built around capabilities from the silicon to the desktop. It merges qOS's kernel and driver model with the Capability Display System, and adds what lies between them.

**Status:** early C23 implementation. The UEFI bootloader, boot image tools, `machc`, `lib/vcore` state machines, and the first kernel (`qk-core`, with backends for AArch64 and RISC-V 64) build with a plain `Makefile` and pass their host and QEMU tests (`make test`, then `make test-boot` and `make test-kernel`, each with a `-rv64` twin). Domains, IPC and sessions have state-space searches with seeded flaws. The Store, the network core and `rc` aren't written. Nothing has run on bare-metal hardware yet.

## Read in this order

| | Document | What it is | State |
|---|---|---|---|
| 00 | [Charter](docs/00-charter.md) | Decisions, principles, how to read the rest | Draft 2 |
| 01 | [Architecture](docs/01-architecture.md) | The whole system, and where the sources conflict | Draft 1 |
| 02 | [Kernel contract](docs/02-kernel-contract.md) | What we need from the kernel, the merge audit, and what's next | Draft 2 |
| 03 | [Core library](docs/03-core-library.md) | `vcore`, rejecting C's PDP-11 heritage | Draft 0 |
| 04 | [POSIX shim](docs/04-posix-shim.md) | Retired: there is no POSIX layer. Kept for its measurement and its clause numbers | Retired |
| 05 | [Storage](docs/05-storage.md) | The Store: a flash-first file system | Draft 0 |
| 06 | [Network](docs/06-network.md) | Connections to names, TLS in the application | Draft 0 |
| 07 | [SDK](docs/07-sdk.md) | One API set, with line-count budgets | Draft 0 |
| 08 | [Command environment](docs/08-command-environment.md) | rc, text windows, no terminals | Draft 0 |
| 09 | [System services](docs/09-system-services.md) | The glue: boot, devices, packages, keys, time, logs, audio | Draft 0 |
| 10 | [Dependency policy](docs/10-dependency-policy.md) | Third-party C dependency rules, made checkable | Draft 1 |
| 11 | [Display system](docs/11-display-system.md) | CDS: the desktop shell | Draft 0.4 |
| 12 | [Toolchain](docs/12-toolchain.md) | Building Valance in C23, and the native C toolchain that replaces any POSIX layer | Draft 2 |
| 13 | [Roadmap](docs/13-roadmap.md) | Order of work, and acceptance criteria | Draft 1 |
| 14 | [Open decisions](docs/14-decisions.md) | What's undecided, each with a recommendation | Live |

Kernel design: [`docs/kernel/`](docs/kernel/README.md), with the code it describes in `experiments/`, `machine/` and `tools/`.

Supporting material: [`docs/evidence/`](docs/evidence/) has measurements and their scripts, and [`docs/research/wayland/`](docs/research/wayland/) has the Wayland study that CDS rests on.

## Sources

| Source | State here |
|---|---|
| qOS design | Merged 2026-11-05 into `docs/kernel/`, `experiments/`, `machine/`, and `tools/`. Valance owns the kernel design now. See [02](docs/02-kernel-contract.md) |
| CDS design | Ported into [11](docs/11-display-system.md), with changes listed in its "Port notes" |
| Sibling projects (NeoVectra, VectraOS-swift, todhchai, AbyssBSD-Rust, AbyssBSD-api-learnings) | Read as prior art, and credited where used. No code taken yet |
| `../chinese-wall` | Clean-room hardware specs, for what's only known from GPL drivers. GPL sources aren't consulted, and BSD and MIT sources are used directly ([10](docs/10-dependency-policy.md), X.13) |
