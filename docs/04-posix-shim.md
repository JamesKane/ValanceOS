# 04. The POSIX shim (retired)

Status: **retired, 2026-12-03.** The owner ruled that Valance has no POSIX layer at all (O-5 as revised, V-29). This file keeps its name and number so that old citations still resolve. The design it held is in git history: `git show 9ab348b:docs/04-posix-shim.md`.

## What was here

A confined guest C library, `vlibc`, offering just enough POSIX to run clang, LLVM, GCC and LLDB as guests on top of `vcore`. It was designed and never built.

## What replaces it

Nothing replaces the shim. Its purpose is met another way: Valance builds its own C toolchain on its core libraries ([12](12-toolchain.md)). Compilers are native programs, so no program on Valance needs a POSIX interface, and the category of "guest" goes away with the shim.

## Why the measurement is kept

**Measured,** 2026-11-05 ([`evidence/libc-imports`](evidence/libc-imports/)): the compiler and debugger stacks together import **539** C library symbols, of which 195 are pure, 322 face the OS, and 22 were unclassified. Per tool: rustc 410, cargo 275, clang with lld 281, LLDB 323.

The limits stated then still apply. It is a ceiling on names and not a measure of use, it was taken against glibc on x86-64, and it unions two clang builds.

The number now reads as the size of what was declined. Hosting those tools meant 322 OS-facing symbols, a dynamic loader, emulated signals and a file-descriptor table, kept honest by a symbol budget and reviewed at every milestone. The retired P.16 to P.18 existed because sibling projects found that a POSIX personality grows more central with every port. Having no personality removes that pull.

## Clauses

P.1 to P.18 and P.2a are retired. The numbers are not reused. Where another document relied on one, this is where the matter went:

| Retired | Was | Now |
|---|---|---|
| P.1 to P.5 | `vlibc` as a guest-only library, its symbol list | No such library. C.23 states the rule for native programs |
| P.2a | Mesa's `gpu` profile of `vlibc` | No Mesa. The GPU stack is first-party (V-31) |
| P.6, P.7 | `posix_spawn` offered, `fork` refused | Spawn is `vcore::spawn` and nothing else (C.17) |
| P.8 | Signals emulated over notes | Notes only (R.11) |
| P.9 | File semantics for build tools | The Store's own semantics ([05](05-storage.md)). Symbolic links and stored modes existed only for this clause: V-34 |
| P.10 | Sockets for cargo, git and LLDB | `vcore::net` only ([06](06-network.md)) |
| P.11 | `isatty` false, no pty symbols | There is no `isatty` to answer (C.20, O-10) |
| P.12, P.13 | No `ptrace`, no `lldb-server` | Unchanged in effect: `debugd` is the only debug route (T.10) |
| P.14 | A guest ELF loader with `dlopen` | Native programs are static, with the SDK's C ABI the one dynamic interface (C.21) |
| P.15 | Guests confined to what the user gave | Every build is confined that way, as a native program (T.27) |
| P.16 to P.18 | Symbol budget, growth guards | Nothing to budget |

## What the ruling costs

Stated in [12](12-toolchain.md) under "What this gives up". In short: no C++ or Rust compiler on Valance, and no third-party program that expects a hosted POSIX environment. Mesa went with it, replaced by a first-party GPU stack (V-31).
