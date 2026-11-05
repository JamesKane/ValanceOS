# 12. Toolchain

Status: draft 0, 2026-11-05. Nothing is built. Sibling projects have done this for Swift and C, not yet for Rust on a capability kernel.

How Valance is built, and how the Rust, clang, LLVM and debugging stacks come to run on it (O-5).

## Two lanes

| Lane | Toolchain | Builds |
|---|---|---|
| **System** | Stock stable Rust, pinned, `aarch64-unknown-none`, `riscv64gc-unknown-none-elf` (installed through rustup: `experiments/shape/build.sh` builds RISC-V's `core` with `RUSTC_BOOTSTRAP`, which is fine for an experiment and not for the real build) | Kernel, `qos`, `vcore`, services, drivers, `vl::*`, `rc` |
| **Hosted** | Patched rustc and LLVM with a `*-unknown-valance` triple, with `std` | Guests, third-party crates that need `std`, applications that choose `std` |

- **T.1** Everything needed to boot to a desktop MUST build in the system lane. The system doesn't depend on the patched toolchain or on a port of anything. It's the same split as VectraOS's D47: tier 0 builds with the stock toolchain, tier 1 needs the patched one.
- **T.2** All first-party code is cross-built on a Linux host until self-hosting (AC-17). Linux here is only a build host.

## The triple

- **T.3** `aarch64-unknown-valance` and `riscv64gc-unknown-valance`, ELF, one TLS model, one code model, PIE. There's no x86-64 until qOS has one (V-4).
- **T.4** Patches are a small series over pinned upstream sources, with fetch, patch and build scripts. VectraOS's `tools/toolchain` is the template, which keeps 3 GB of sources outside the tree.

**Upstreaming.** Rust's [target tier policy](https://doc.rust-lang.org/rustc/target-tier-policy.html) sets minimal requirements for tier 3, and says targets should implement as much of the standard libraries as is appropriate. Per a [policy text quoted in a PR](https://github.com/rust-lang/rust/pull/138011), adding a `std`-supporting target also needs `cc` and `libc` support, and a minimal target first is suggested. Valance would be a poor upstream citizen today, with no kernel. Decided: out of tree until it boots and the interface settles, then propose it (V-6).

## Rust `std`

**Measured:** `library/std/src/sys` in Rust 1.99's source separates each platform concern: `alloc args env fd fs io net os_str pal path pipe process random stdio sync thread thread_local time`. Non-Unix platforms already live there: `pal` has `hermit`, `motor`, `xous`, `uefi`, `windows` and others, and `motor` has its own `fs` and `net/connection` files. So a non-POSIX `std` has precedents in-tree. It's a matter of writing about twenty modules, with no POSIX in between.

- **T.5** `std` on Valance MUST be a native port: `sys/pal/valance` and its siblings, on `vcore`. It MUST NOT go through `vlibc`. So a plain Rust program is a native program, using `std`'s API.

| `std` module | Implementation |
|---|---|
| `alloc` | `vcore::mem` |
| `args`, `env` | Start record. `env::set_var` changes a local copy |
| `fs`, `path` | `vcore::store` through the namespace. `/`-separated UTF-8 |
| `os_str` | UTF-8 (C.4). `OsStr` with non-UTF-8 bytes can't arise from the system |
| `net` | `vcore::net`. `TcpStream` is `plain()`, so it needs that right (N.7) |
| `process` | `vcore::spawn` |
| `thread`, `thread_local`, `sync` | `vcore::thread`, `sync`. Futex-like parker on Signals (Q-19) |
| `time` | `vcore::time` |
| `stdio`, `pipe` | Start-record Streams |
| `random` | Q-22 |
| `fd` | Absent. `std::os::valance` exposes capabilities |

Third-party crates break where they call `libc` directly or assume Unix. `libc` itself needs a target definition. A dependency that needs `rustix` or `mio` has no port (X-table in [10](10-dependency-policy.md)).

## rustc

rustc is Rust plus LLVM, and it needs both shims.

| Need | Mechanism |
|---|---|
| Rust side | `std` port (T.5), plus the `libc` crate for what it calls directly. **Open:** how much of `rustc_driver`'s 266 imported C library symbols is direct, and how much comes through `std`, which disappears |
| LLVM side | `vlibc`, libc++, libunwind |
| Proc macros | `dlopen` (P.14). rustc's `.so` macros run inside the compiler, so a build's proc macros are confined with the build (P.15) |
| Linker | `rust-lld`, spawned. No `cc` driver needed for pure Rust |
| Parallelism | Threads. The jobserver needs a Valance implementation on a session rather than a FIFO: patch the `jobserver` crate |
| Memory | Large `mmap`, including file-backed for metadata (Q-13, Q-16) |
| Stack overflow | Guard pages and a handler (Q-14) |

- **T.6** The host builds a rustc for the Valance triple, by normal cross-compilation. The result runs under QEMU first.

## clang, lld, LLVM

- **T.7** LLVM's `LLVM_ON_UNIX` Support layer runs on `vlibc`. `HAVE_POSIX_SPAWN` is set, so its `fork` path is dead (**Measured** in `Program.inc`). The `Valance` OS type goes into Triple, Clang's driver gets a small `ToolChain` subclass, and libc++, libunwind and compiler-rt builtins build against `vlibc`. todhchai's and VectraOS's patch series show the work is modest, and they exist for `*-unknown-vectraos`.
- **T.8** Sanitizers aren't in the first pass. They need fixed shadow mappings and a runtime. Sanitizer runs on first-party code happen on the Linux host, with host-tested crates.

## Cargo

**Measured:** cargo imports 275 libc symbols, including `isatty`, `tcgetattr` and `tcsetattr`. Its dependency tree is large, with `curl`, TLS and git bundled, and it's the worst case for O-9, though it's a guest.

- **T.9** Cargo runs with vendored sources and `--offline` by default. A fetch is a separate, explicit step with a network grant, which is a native tool, or cargo itself where the user allows it (V-18). So the usual build has no network, even if a `build.rs` wants one.

## Debugging

**Decided: stock LLDB, against a native Rust debug stub.**

```text
 Linux host or Valance                 Valance target
 ┌────────────────┐    gdb-remote     ┌──────────────┐   Debug right  ┌─────────┐
 │ LLDB (stock)   │ ◀───────────────▶ │ debugd       │ ─────────────▶ │ target  │
 └────────────────┘  Stream or TCP    │ Rust         │     (Q-12)     │ domain  │
                                      └──────────────┘                └─────────┘
```

The obvious route is to port `lldb-server`. But `lldb-server` is a C++ program of 147 MB here, with 313 imported C library symbols, and it exists to wrap `ptrace`. LLDB needs only something that speaks gdb-remote. That's a far smaller piece, and it can be Rust.

- **T.10** `debugd` MUST speak the gdb-remote protocol over a Stream, using the Debug right on a target (Q-12). `gdbstub` is measured at 11 crates, depth 2, and `gdbstub_arch` at 12, depth 3, so both pass policy. The stub is what LLDB, GDB and other tools already understand, so this also gives debugging from the Linux host from the first boot, before anything is ported. It needs no `ptrace` emulation (P.12).
- **T.11** LLDB's client runs as a guest on Valance later. It's built with `LLDB_ENABLE_LIBEDIT=OFF`, `LLDB_ENABLE_CURSES=OFF`, `LLDB_ENABLE_PYTHON=OFF`, `LLDB_ENABLE_LUA=OFF`, `LLDB_ENABLE_LIBXML2` as needed. It takes line input from its text window (R.2), and a target's stdio arrives over Streams.
- **T.12** All debugging takes a capability. A developer can debug what they spawned, and an application can't be debugged without a grant. `Child` can't be sent, so a parent mints a separate, sendable Debug capability to give `debugd` (Q-12).
- **T.13** Crash records (G.19) open in the same tools: `debugd` can serve one as a stopped target.
- **T.14** A Valance-aware front end, showing capabilities, sessions, rings and leases in the way NeoVectra's `dbg` understands handles, is a later native tool. Python scripting in LLDB is unavailable, and it's the feature developers will most miss.

Symbols: DWARF 5. `gimli`, `object` and `addr2line` pass policy (0 to 1 dependencies), for native backtraces.

## Building Valance

- **T.15** One command builds an image: `cargo xtask image --board sky1`. It runs `machc`, builds the kernel, services and boot image, and signs it. `xtask` follows AbyssBSD-Rust's pattern, and it uses `std` as a host tool.
- **T.16** Builds MUST be reproducible and offline (X.6), and every artifact is hash-pinned. NeoVectra's ADR-0003 (no registries) is the direction.
- **T.17** CI runs host tests, checkers, compile-fail cases at the release opt level, `vaudit`, and QEMU boot tests. Rust's discarded-const trap (qOS 03) means opt level matters.

## A developer's session

```rc
# A project window. rc builds the namespace; nothing else is reachable.
rfork n
bind -c $home/src/app /work
bind /pkg/toolchain/bin /bin
cd /work
cargo build --offline
```

The compiler runs with access to `/work` and the toolchain, not `$home`. Hostile proc macros and `build.rs` scripts are the supply-chain problem of every Rust project today, and P.15 reduces them to the project directory, with no extra machinery.

## Self-hosting

- **T.18** Valance is self-hosting when a clean image, on a board, rebuilds its system lane with its own rustc and produces a bit-identical result to the cross-build (AC-17). Bit-identity is checked before claiming it.
- **T.19** Building rustc and LLVM themselves on Valance isn't required for self-hosting. Bootstrapping those is a later goal, and CI can keep cross-building them.

## Risk

| Risk | Note |
|---|---|
| rustc's memory and file use | It's a demanding guest: heavy `mmap`, many threads, thousands of files. It is also the first serious test of Q-13, the Store and the single kernel lock |
| Patch series upkeep | Every rustc and LLVM bump. Pin firmly and update on purpose |
| Dynamic loader | C++ exceptions across `dlopen`, TLS in shared objects, `dl_iterate_phdr` |
| Tier 3 reality | The target may break upstream at any time ([no guarantees at tier 3](https://doc.rust-lang.org/rustc/target-tier-policy.html)), and we fix it ourselves |
| Performance | Sky1's A720 is a slower build host than a desktop x86 machine, and QEMU TCG on x86 slower still. Hence V-4 |
