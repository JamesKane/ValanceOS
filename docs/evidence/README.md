# Evidence

Measurements behind the claims marked *Measured*, with what's needed to rerun them. All were taken on 2026-11-05 on an x86-64 Fedora machine with Rust 1.99.0.

## `crates/`: dependency trees

    python3 measure.py aarch64-unknown-linux-gnu results-linux-aarch64.tsv
    python3 measure.py aarch64-unknown-none      results-bare-metal.tsv

Run it from an empty scratch directory: it creates throwaway probe crates in the current directory. `cargo tree` resolves metadata, downloading the registry index only, and no crate code or build script runs.

Columns: crate, version, default features, chosen features, transitive crates (the crate itself not counted), longest chain, target, and native-code indicators (`*-sys`, `cc`, `cmake`, `bindgen`).

Limits:

- **Use the Linux results.** The bare-metal run hides platform dependencies: `winit` shows 9 there and 73 on Linux. That result is why X.4 exists. Valance's real figure, for a crate that had a port, would be somewhere between.
- Crates are counted, not lines. A trivial crate and a huge one count alike.
- Versions are whatever `*` resolved to on the day. `rustls-rustcrypto` and `nvme` failed to resolve.
- `gdbstub` and `gdbstub_arch` were measured by hand after this script ran (11 crates at depth 2, and 12 at depth 3), and aren't in the TSV.

## `libc-imports/`: what the toolchains ask of a C library

    python3 -I classify.py "$(rustc --print sysroot)" ~/.local/share/swiftly/toolchains/6.4.1/usr > summary.txt

Reads dynamic imports with `nm -D --undefined-only`, keeps `@GLIBC_` symbols, and sorts them into categories with regular expressions. `libc-imports.json` has the full lists, per tool and per category. Binary paths are in the script, and are specific to this machine.

This is a historical record. The shim it sized was retired on 2026-12-03 ([04](../04-posix-shim.md)), and the numbers now show what was declined.

Limits, also stated in [04](../04-posix-shim.md):

- It's a **ceiling on names**, not a measure of use.
- x86-64 and glibc, so fortify names such as `__printf_chk` inflate some categories.
- Two clang builds are unioned, and statically linked code is seen only through what it imports.
- Categories are by pattern and were not reviewed one by one. 22 symbols fell through to `other`, some of which plainly belong to `math` or `process`.

## Elsewhere

| Claim | How to check |
|---|---|
| `fork` is LLVM's fallback | `llvm/lib/Support/Unix/Program.inc`, in `../../VectraOS-swift/.cache/toolchain/work/llvm-project` |
| LLDB's optional dependencies | `lldb/cmake/modules/LLDBConfig.cmake`, same tree |
| FreeBSD LLDB plugin size | `wc -l lldb/source/Plugins/Process/FreeBSD/*.cpp`: 3,167 lines |
| `std`'s platform layout | `ls $(rustc --print sysroot)/lib/rustlib/src/rust/library/std/src/sys{,/pal}` |
| `sys/tcp` size and `unsafe` | `../../AbyssBSD-Rust/sys/tcp` |
