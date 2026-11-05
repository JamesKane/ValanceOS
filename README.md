# Valance

An operating system written in Rust, built around capabilities from the silicon to the desktop. It merges qOS's kernel and driver model with the Capability Display System, and adds what lies between them.

**Status:** specification. Nothing here runs on hardware, and no kernel exists. There are draft architecture documents, the merged qOS design with its experiments and `machc`, and measurements behind many of the claims.

## Read in this order

| | Document | What it is | State |
|---|---|---|---|
| 00 | [Charter](docs/00-charter.md) | Decisions, principles, how to read the rest | Draft 0 |
| 01 | [Architecture](docs/01-architecture.md) | The whole system, and where the sources conflict | Draft 0 |
| 02 | [Kernel contract](docs/02-kernel-contract.md) | What we need from the kernel, the merge audit, and what's next | Draft 1 |
| 03 | [Core library](docs/03-core-library.md) | `vcore`, rejecting C's PDP-11 heritage | Draft 0 |
| 04 | [POSIX shim](docs/04-posix-shim.md) | Just enough for the compiler stacks, with measured scope | Draft 0 |
| 05 | [Storage](docs/05-storage.md) | The Store: a flash-first file system | Draft 0 |
| 06 | [Network](docs/06-network.md) | Connections to names, TLS in the application | Draft 0 |
| 07 | [SDK](docs/07-sdk.md) | One API set, with line-count budgets | Draft 0 |
| 08 | [Command environment](docs/08-command-environment.md) | rc, text windows, no terminals | Draft 0 |
| 09 | [System services](docs/09-system-services.md) | The glue: boot, devices, packages, keys, time, logs, audio | Draft 0 |
| 10 | [Dependency policy](docs/10-dependency-policy.md) | The crate and C rules, made checkable, with 89 crates measured | Draft 0 |
| 11 | [Display system](docs/11-display-system.md) | CDS: the desktop shell | Ported from `../desktop`, Draft 0.4 |
| 12 | [Toolchain](docs/12-toolchain.md) | Building Valance, and porting Rust, clang and LLDB | Draft 0 |
| 13 | [Roadmap](docs/13-roadmap.md) | Order of work, and acceptance criteria | Draft 0 |
| 14 | [Open decisions](docs/14-decisions.md) | What's undecided, each with a recommendation | Live |

Kernel design: [`docs/kernel/`](docs/kernel/README.md), with the code it describes in `experiments/`, `machine/` and `tools/`.

Supporting material: [`docs/evidence/`](docs/evidence/) has measurements and their scripts, and [`docs/research/wayland/`](docs/research/wayland/) has the Wayland study that CDS rests on.

## Sources

| Source | State here |
|---|---|
| `../qOS` | **Merged 2026-11-05,** and frozen. Valance owns the kernel design now. See [02](docs/02-kernel-contract.md) |
| `../desktop` | Ported, with every change listed in [11](docs/11-display-system.md), "Port notes" |
| Sibling projects (NeoVectra, VectraOS-swift, todhchai, AbyssBSD-Rust, AbyssBSD-api-learnings) | Read as prior art, and credited where used. No code taken yet |
| `../chinese-wall` | Clean-room hardware specs, for what's only known from GPL drivers. GPL sources aren't consulted, and BSD and MIT sources are used directly ([10](docs/10-dependency-policy.md), X.13) |
