# 10. Dependency policy

Status: draft 1, 2026-12-03. Updated for the move to modern C23 (V-27), and for the end of the guest tier (O-5 as revised, V-29). The rule is the owner's (O-9), and so is the budget (V-5). The crate measurements below are preserved as historical record from the Rust phase; with the active codebase in C23, third-party code is limited to audited, trimmed C libraries (X.8–X.12) or written in-tree.

> We may only use crates with shallow dependency trees that can be audited. Otherwise, we wrap high-quality C libraries that have all unused code paths ruthlessly removed, where a full rewrite in Rust is not practical.

This document turns that into something a build can check.

## Tiers

Different code carries different risk, so the rule is applied at different strengths. A tier is a property of where the code runs.

| Tier | What | Third-party code |
|---|---|---|
| **0 Kernel** | `qk-core`, `qk-arch`, `boot/loader`, `runtime/`, `machc` output | **None.** Freestanding C23 (`<stddef.h>`, `<stdint.h>` only), zero libc, zero third-party code |
| **1 Trusted services** | Supply server, drivers, Store, `netd`, Session Authority, Scene Core, Key service | Vendored, audited C libraries (trimmed per X.9) or first-party C23 |
| **2 SDK and applications** | `vcore`, `vl::*`, first-party applications | Vendored, audited C libraries or first-party C23 |
| **3 Named C** | TLS/crypto, any codec. Not Mesa: the GPU stack is first-party (V-31) | Per-library exception, trimmed and wrapped, X.8 to X.12 |
| **4 Guests** | *Retired 2026-12-03.* It held clang, LLVM, GCC and LLDB | Nothing is ported as a guest (O-5). The toolchain is first-party code in tier 2 ([12](12-toolchain.md)) |
| **Host** | Build tools that don't ship | Rule of thumb only. Generated output is reviewed |

Tier 0 is stricter than O-9 asks. The rule as given would permit shallow crates in the kernel. qOS's position is none, and a kernel has few reasons to want one.

Tier 4 existed because O-5 once required running compiler stacks that could never satisfy this policy: LLVM is millions of lines of C++ (from memory). The owner's ruling V-1 put them outside the budget as confined guests. O-5 as revised removes the need. Valance writes its own C toolchain, which is first-party code that someone can read (T.25), so O-9 and O-5 no longer pull against each other. The stock GCC and Clang of the bootstrap lane are host tools: they don't ship.

## The budget

- **X.1** A direct dependency in tier 1 or 2 MUST resolve, with minimal features on a real target, to no more than **12 transitive crates** at **depth 3** or less (V-5, closed).
- **X.2** Crates from one audited family MAY be counted as one when they share maintainers and release together, such as RustCrypto's. The audit record says so. This is the one softening, and each use is written down.
- **X.3** Every feature flag is chosen, and `default-features = false` is the norm.
- **X.4** Measurement MUST use a real OS target. **Measured:** a bare-metal target hides platform crates, and looks far better than the truth. `winit` is 9 crates on `aarch64-unknown-none`, and 73 on `aarch64-unknown-linux-gnu`. `iced` goes from 144 to 236.
- **X.5** Crates that fail the budget are candidates for reimplementation, or for reading as a reference within their licence.
- **X.6** All third-party code is vendored, pinned by hash, and built with no network. CI MUST fail on a registry or git source, on a changed hash, on a new transitive crate without a recorded review, or on `build.rs` or a proc macro that isn't on an allow list. Proc macros and build scripts run on developers' machines, and a dependency's macro can expand to `unsafe` in a `forbid` crate (qOS 03), so they're trusted code.
- **X.7** Each vendored crate MUST have a record in `third_party/`: version, licence, line count, reviewer, date, what the project uses it for, and how to replace it.

Line count matters more than crate count, and it isn't measured yet: a 50-line crate and a 50,000-line crate count the same here. It's the next improvement to make to `evidence/crates/measure.py`, and X.1 should be restated when that's done.

## Wrapping C

- **X.8** A C library is permitted when a Rust rewrite isn't practical, and the library is of high quality: widely deployed, actively fuzzed, permissively licensed, buildable with no configure-time probing of the host. The decision is recorded per library.
- **X.9** It MUST be trimmed. Only the used code enters the tree, by deletion and compile-time options, and the remainder is listed. Examples: SQLite with its `OMIT` flags, a codec with its decoder alone.
- **X.10** It MUST run with least authority, in a domain of its own where the interface allows. Parsing untrusted data in C belongs behind a process boundary, sending only validated results back. The GPU stack was the accepted exception while it was Mesa. It is first-party now (V-31), so no third-party C runs in the Renderer.
- **X.11** Its binding MUST be a small `unsafe` module with stated invariants, in one crate, and no C type escapes it.
- **X.12** A C library MUST link against the native toolchain's support library (V-30), or be given a tiny freestanding shim written for that library alone. A wrapped library MUST NOT bring a POSIX interface with it, since there is none to meet it. There is no exception: Mesa was the one, and it is replaced (V-31).

## Provenance

- **X.13** GPL source MUST NOT be consulted when writing code. Hardware knowledge from GPL drivers comes only through `../chinese-wall/specs`, following its clean-room process. This covers Linux drivers above all. Published standards, BSD and MIT sources, and hardware manuals are fine.
- **X.14** Code taken from sibling projects keeps its licence and history. All of them are the owner's. AbyssBSD-Rust and KaOS are BSD-2-Clause, and Cortland, NeoVectra, VectraOS-swift, todhchai and croi are BSD-3-Clause, whose notices must be kept. Taken from Cortland so far, at 7223d61: the AArch64 instruction cache sync, which follows its `sync_icache`, and the names of three lease flaws. Valance's own licence is V-3.
- **X.15** Firmware blobs (`mali_csffw.bin`, VPU firmware) are listed, with their source and terms, and treated as foreign objects (qOS rule 12).

## Measured candidates (historical Rust crate survey)

Resolved with `cargo tree` on 2026-11-05 against `aarch64-unknown-linux-gnu` before the move to C23, default features off unless noted. Kept as historical record in [`evidence/crates`](evidence/crates/). "Depth" is the longest chain below the crate.

| Purpose | Crate | Crates | Depth | Native code | Verdict |
|---|---|---|---|---|---|
| Parsing, data | `bitflags`, `zerocopy`, `hashbrown`, `spin` | 0 | 0 | | Pass |
| | `serde` | 1 | 1 | | Pass; proc macro needs allow-listing |
| | `postcard` | 10 | 5 | | Over on depth. Sessions don't need it |
| | `heapless` | 3 | 2 | | Pass |
| ELF, debug | `gimli`, `elf` | 0 | 0 | | Pass |
| | `object`, `addr2line` | 1 | 1 | | Pass |
| | `gdbstub` | 11 | 2 | | Pass |
| | `gdbstub_arch` | 12 | 3 | | Pass |
| Firmware tables | `fdt` | 0 | 0 | | Pass |
| | `acpi` | 8 | 3 | | Pass |
| | `aml` | 11 | 3 | | Pass, though it runs in the supply path: review hard (qOS 04) |
| | `uefi` | 14 | 4 | | Over budget |
| Virtio | `virtio-drivers` | 13 | 4 | | Over; reference only |
| Compression | `lz4_flex`, `ruzstd` | 0 | 0 | | Pass |
| | `miniz_oxide` | 1 | 1 | | Pass |
| | `zstd` | 8 | 5 | C | Over on depth. `ruzstd`, or trimmed C |
| Hash, crypto | `blake3` | 6 | 2 | `cc` | Pass; prefer a pure build |
| | `sha2` | 8 | 4 | | Family (X.2) |
| | `x25519-dalek` | 6 | 3 | | Pass |
| | `chacha20poly1305` | 13 | 4 | | Family (X.2) |
| | `aes-gcm` | 16 | 4 | | Family (X.2) |
| | `ed25519-dalek` | 15 | 5 | | Family (X.2) |
| | `ml-kem` | 18 | 4 | | Family (X.2) |
| | `ring` | 7 | 2 | C, asm | Named C (X.8) |
| | `aws-lc-rs` | 12 | 4 | Large C, `cmake` | Reject |
| TLS | `rustls` + `ring` | 13 | 3 | C, asm | Pass, with X.2 and the `ring` record |
| | `rustls` defaults | 18 | 5 | `aws-lc-sys` | Reject |
| Network | `smoltcp` | 7 | 3 | | Pass, not chosen for `netd` |
| | `httparse` | 0 | 0 | | Pass |
| | `snow` | 3 | 2 | | Pass |
| | `h2` | 18 | 3 | | Over |
| | `quinn-proto` | 33 | 4 | `cc` | Over |
| | `quiche` | 45 | 6 | BoringSSL | Reject |
| | `hickory-proto` | 48 | 10 | | Reject |
| | `boringtun` | 55 | 7 | `cc` | Reject |
| Fonts, text | `ttf-parser`, `unicode-segmentation`, `unicode-bidi` | 0 | 0 | | Pass |
| | `ab_glyph`, `fontdue` | 3 | 2 to 3 | | Pass |
| | `rustybuzz` | 11 | 2 | | Pass |
| | `swash` | 10 | 5 | | Over on depth |
| | `skrifa` | 16 | 5 | | Over |
| | `icu_segmenter` | 24 | 7 | | Over |
| | `cosmic-text` | 29 | 5 | | Over |
| 2D | `zeno` | 0 | 0 | | Pass |
| | `tiny-skia` | 7 | 2 | | Pass |
| | `lyon` | 10 | 6 | | Over on depth |
| | `vello_cpu` | 24 | 5 | | Over |
| | `vello` (defaults) | 86 | 7 | | Reject |
| GPU | `ash` | 0 | 0 | | Pass: bindings only |
| | `naga` | 29 | 5 | | Host tool at most |
| | `wgpu` (defaults) | 62 | 7 | | Guest ports only |
| Images | `zune-jpeg` | 1 | 1 | | Pass |
| | `image` | 6 | 3 | | Pass, minimal |
| | `png` | 9 | 3 | | Pass |
| Toolkits | `accesskit` | 1 | 1 | | Pass |
| | `winit` (defaults) | 73 | 8 | | Guest ports only |
| | `egui` | 53 | 7 | | Reject |
| | `iced` (defaults) | 236 | 10 | | Reject |
| | `slint` (defaults) | 345 | 13 | | Reject |
| Runtime | `async-task` | 0 | 0 | | Pass |
| | `tokio` (no features) | 1 | 1 | | Passes by count, not needed (C.1) |
| | `embassy-executor` | 16 | 5 | | Over |
| Storage | `redb` | 1 | 1 | | Pass. Candidate for application data |
| | `fatfs` | 3 | 1 | | Pass |
| | `gpt` | 8 | 3 | | Pass |
| | `sled` | 15 | 3 | | Over |
| | `rusqlite` | 10 | 3 | SQLite | Candidate as trimmed C |
| Scripting, sandbox | `wasmi` | 7 | 2 | | Pass |
| | `wasmtime` (no features) | 35 | 6 | | Over |
| | `cranelift-codegen` | 28 | 6 | | Over |
| Audio | `symphonia` | 11 | 4 | | Over on depth |
| | `rubato` | 13 | 4 | | Over |
| | `opus` | 5 | 4 | libopus | Trimmed C candidate |

Reading this:

- **The low layers pass.** Parsers, compression, fonts, ELF and DWARF are shallow.
- **The middle thins.** Crypto works as a family. TLS works, if the provider is chosen.
- **The top fails.** No toolkit, GPU abstraction, QUIC stack or DNS library in Rust passes. So the rule's real effect is that **we write the toolkit, DNS, HTTP/2 and QUIC layers**. That's a large amount of work, known now rather than discovered later ([13](13-roadmap.md)).
- **`rustix`, `libc`, `nix`, `mio`** are irrelevant: nothing first-party runs on Unix. They appear in third-party trees, and a crate that requires them has no port until someone writes one.

## Named C libraries

| Library | Why not Rust | Trim | Domain | Status |
|---|---|---|---|---|
| ~~Mesa~~ | *Removed 2026-12-03.* The Vulkan implementation, Mali driver and shader compiler are written first-party (V-31). Mesa's MIT sources remain readable as a reference (X.13) | | | Removed |
| `ring`'s C and assembly | Constant-time primitives need asm | Already small | Application | Proposed (V-13) |
| SQLite | Widely deployed, intensively tested; no Rust equal | `OMIT` flags, no extensions | Application | Candidate |
| libopus, dav1d | Performance, extensive tuning | Decoder paths | Own domain | Candidate |

## Enforcement

- **X.16** A tool `vaudit` MUST run in CI, and print per tier: crates, depth, lines, licences, native code, build scripts, proc macros. It fails on budget or on an unrecorded change. It is the same measurement as `evidence/crates/measure.py`, made into a gate.
- **X.17** Dependency numbers are published with each release, as a tracked metric.
