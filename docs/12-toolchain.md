# 12. Toolchain

Status: draft 2, 2026-12-03. Rewritten for the owner's ruling that Valance has no POSIX layer and builds its own C toolchain (O-5 as revised, V-29). The bootstrap lane builds today from the root `Makefile`. The native toolchain is decided here and unbuilt.

How Valance is built, and how Valance comes to build itself.

## The decision

> Rather than adding any POSIX layer at all, we build a new modern C toolchain on our core libraries, as Lattice and SAS did for the operating systems of the 1980s and early 1990s. (Owner, 2026-12-03)

The earlier plan ported clang, LLVM, GCC and LLDB as confined guests on a POSIX shim ([04](04-posix-shim.md), retired). That shim was 322 OS-facing symbols of somebody else's operating system (**Measured**, 04), there only so that compilers written for Unix could run.

The precedent is the vendor toolchain of that period (**From memory**): Lattice C, later SAS/C, shipped a compiler, assembler, linker, librarian, source-level debugger and make for a system with no Unix under it, with a library written straight onto that system's own calls. The compiler was a native citizen of its OS. Valance takes that shape.

## Two lanes

| Lane | Toolchain | Builds | State |
|---|---|---|---|
| **Bootstrap** | Stock GCC 16 (host tools and tests) and Clang 23 with `ld.lld` and `lld-link`, `-std=c23 -ffreestanding -fno-jump-tables`, on a Linux host | Everything, today: kernel, UEFI loader, `runtime/`, `vcore`, `machc`, `vimage`. Later the native toolchain's own first build | Working |
| **Native** | The Valance toolchain: first-party C23 on `vcore`, running on the Linux host and on Valance from one source | The same tree, then itself | Unbuilt |

- **T.1** Everything needed to boot to a desktop MUST build in the bootstrap lane until the native lane passes T.26. The system never depends on a port of anything.
- **T.2** All first-party code is cross-built on a Linux host until self-hosting (AC-17). Linux here is only a build host.
- **T.3** *Retired 2026-12-03.* It defined `*-unknown-valance` triples for a patched clang. Stock clang cross-builds with its freestanding ELF targets, as `user/probe` does now, and nothing is patched.
- **T.4** *Retired 2026-12-03.* It governed a patch series over upstream compilers. There is none.
- **T.5, T.6, T.7, T.9** *Retired 2026-12-03.* Rust's `std`, rustc, LLVM on `vlibc`, and cargo. None is ported.

## The native toolchain

All names are placeholders (V-16).

| Tool | Does | Notes |
|---|---|---|
| Driver and compiler | C23 source to object code | Front end and code generators in one program. No separate preprocessor binary |
| Code generators | AArch64 and RISC-V 64 | The kernel's two architectures |
| Assembler | The assembly the tree contains | `qk-arch-*` and the loader have hand-written entry code |
| Linker | Static ELF executables | Native programs are static (C.21, V-17) |
| Librarian | Archives of objects | |
| Support library | What compiled code calls without asking | Scope is V-30 |
| Make | Rebuilds what changed | Runs the tree's build. The dialect is open, below |
| Debugger | Source-level, on Valance | Under "Debugging" |

- **T.20** The toolchain MUST be first-party C23 on `vcore`. It MUST NOT need a POSIX interface, on Valance or as a condition of its design. On Valance each tool is a native program like any other. There is no guest category.
- **T.21** Each tool MUST also build and run on the Linux host, with the operating system behind an ops-struct seam, as `qk-core` and `vcore` do it (A.18). The host build is the cross-compiler, and it is where the toolchain is tested, fuzzed and run under sanitizers (T.8). This is the roadmap's "host first" rule: the compiler doesn't wait for a kernel.
- **T.22** The language is C23 as this tree writes it. The measure of "enough" is that the toolchain compiles the system lane and itself. It MUST give the checks the kernel's design rests on (V-27): an error on a `switch` over an enumeration that misses a case, and no jump tables when asked. C++ is not a goal, and neither is any other language.
- **T.23** Targets are AArch64 and RISC-V 64, with ELF output and DWARF 5 debug information. One TLS model and one code model, chosen once.
- **T.24** Output MUST be deterministic: the same inputs give the same bytes, on the host or on Valance, on any day and from any directory. No timestamps, no absolute paths, no ordering that depends on a hash seed or an address. AC-17 can't be checked without this.
- **T.25** The toolchain MUST be small enough to read (principle 10). It counts against no third-party budget, because it is first-party code. Its size is a tracked number once a first version exists.
- **T.26** Bootstrapping MUST reach a fixed point. Stock compilers build the toolchain (stage 0), that toolchain builds itself (stage 1), and stage 1 builds itself again (stage 2). Stages 1 and 2 MUST be bit-identical. A seeded miscompilation MUST be shown to break the comparison, or the check proves nothing (A.19).
- **T.27** A build MUST run in a domain with only what its user gave it: typically a project directory, the toolchain read-only, and no network. A build can't read `$home` unless given it. The retired P.15 said this of guests. It is simpler now, because the compiler is an ordinary native program and gets the ordinary confinement.
- **T.8** Sanitizers and fuzzers stay on the Linux host, using stock compilers on host-testable code. The native toolchain has no sanitizer runtime in its first form.

**The stock compilers stay useful after bootstrap.** Two independent compilers building the same tree is a differential test of the native one, for as long as the bootstrap lane is kept working. It also bounds the trust placed in any one compiler binary. So the bootstrap lane isn't deleted when the native lane passes: keeping it is cheap, and losing it removes the only outside check.

**How large a job is it?** **From memory:** small C compilers that build real programs exist at around ten thousand lines for a front end and a simple code generator, with permissive licences. X.13 lets BSD and MIT sources be read directly. Whether Valance's compiler is written fresh or adapted from one is V-32. Nobody has measured what this tree asks of a compiler, and that count is the first piece of evidence to gather (under "Open").

### What compiled code stands on

There is no hosted C environment on Valance. A program's entry point takes the start record (03), and its library is `vcore`. O-4 already rejected `errno`, `FILE*`, `environ`, locale and signals for native code, and nothing needs them back for a guest now.

A compiler still emits calls nobody wrote: block copies, long division where a target lacks it, floating-point helpers. Those need a home, and third-party C (tier 3 in [10](10-dependency-policy.md)) expects more of ISO C than `vcore` offers. How much of ISO C's library the toolchain ships is the owner's to call (V-30).

## Debugging

**Decided: a native C23 debug stub, with stock debuggers on the host and a native debugger on Valance.**

```text
 Linux host                            Valance target
 ┌────────────────┐    gdb-remote     ┌──────────────┐   Debug right  ┌─────────┐
 │ LLDB or GDB    │ ◀───────────────▶ │ debugd       │ ─────────────▶ │ target  │
 │ (stock, host)  │       TCP         │ C23          │     (Q-12)     │ domain  │
 └────────────────┘                   └──────┬───────┘                └─────────┘
                                             │ session
                                      ┌──────▼───────┐
                                      │ native       │
                                      │ debugger     │
                                      └──────────────┘
```

- **T.10** `debugd` MUST speak the gdb-remote protocol over a Stream, using the Debug right on a target (Q-12). Stock LLDB and GDB on the Linux host already understand it, which gives debugging from the first boot with nothing ported. It needs no `ptrace`, and there is none.
- **T.11** *Retired 2026-12-03.* It ran LLDB's client on Valance as a guest.
- **T.12** All debugging takes a capability. A developer can debug what they spawned, and an application can't be debugged without a grant. `Child` can't be sent, so a parent mints a separate, sendable Debug capability to give `debugd` (Q-12).
- **T.13** Crash records (G.19) open in the same tools: `debugd` can serve one as a stopped target.
- **T.14** The debugger on Valance is a native tool, in a text window (R.2), reading the DWARF the native compiler wrote. It shows capabilities, sessions, rings and leases as first-class things, in the way NeoVectra's `dbg` understands handles. It was "a later native tool" when LLDB was to be ported. It is now the only debugger that runs on Valance, so it is needed by M7.

Because host debuggers read the native compiler's output, its DWARF 5 is checked against stock readers on the host from the start (T.23).

## Building Valance

- **T.15** The root `Makefile` builds the tools, bootloader, kernel, and host unit tests (`make all`, `make test`), and the Python runners verify real UEFI and kernel boots (`make test-boot`, `make test-kernel`).
- **T.16** Builds MUST be reproducible and offline (X.6), and every artifact is hash-pinned. NeoVectra's ADR-0003 (no registries) is the direction.
- **T.17** CI runs `make test`, `make test-boot`, `make test-kernel`, and `-Wall -Wextra -Werror -Wswitch-enum` across both GCC and Clang. The native compiler joins as a third when it can build the tree.

The build today leans on GNU make and Python on the host. Neither exists on Valance. Self-hosting needs the build to be expressible with the native make and `rc`, which is open below.

## A developer's session

```rc
# A project window. rc builds the namespace; nothing else is reachable.
rfork n
bind -c $home/src/app /work
bind /pkg/toolchain/bin /bin
cd /work
make test
```

The compiler runs with access to `/work` and the toolchain, not `$home` (T.27).

## Self-hosting

- **T.18** Valance is self-hosting when a clean image, on a board, rebuilds its system lane and its own toolchain with the native toolchain, and the result is bit-identical to what the same toolchain produces on the Linux host (AC-17). Bit-identity is checked before claiming it.
- **T.19** *Retired 2026-12-03.* It excused clang and LLVM from being rebuilt on Valance. The toolchain is first-party now, and T.18 includes it.

## What this gives up

Said plainly, because the old plan promised these and this one doesn't.

| Given up | Consequence |
|---|---|
| clang, LLVM, GCC on Valance | The native compiler is the only compiler on the system |
| C++ | No C++ program is built on Valance, and Valance plans no C++ runtime. Porting C++ code to C is somebody else's problem (owner, 2026-12-03) |
| Rust on Valance | rustc needs LLVM and a hosted C library. `experiments/` stays a host-only record |
| LLDB on Valance | Host LLDB still attaches through `debugd`. On Valance the debugger is native (T.14) |
| Mesa | Replaced, not ported: Vulkan, the Mali driver and the shader compiler are written from scratch on `vcore`, as a Vulkan-compliant replacement so that graphics code isn't rewritten (V-31, V-35). lavapipe goes with it |
| Any program that expects a hosted POSIX environment | git, an SSH client, `wgpu`, a web engine. Each is written natively or is absent |
| The optimiser of a mature compiler | A new code generator will be slower than clang's. V-33 |

## Risk

| Risk | Note |
|---|---|
| Code quality | V-27 chose C23 partly on IPC cost measured with clang: 159 cycles per send. A first code generator won't match it. Which compiler builds release images until it's measured is V-33 |
| Compiler bugs | A wrong compiler breaks everything quietly. Hence T.26, and the stock compilers as a standing differential test |
| Scope | A compiler, an assembler, a linker, a debugger and a make are each a real program. It adds to what [10](10-dependency-policy.md) already says we write ourselves |
| The GPU stack | First-party since V-31, and built by this toolchain. Its shader compiler is a second code generator project beside the C one |
| Two architectures | Two code generators from the start, one of them for a board that hasn't arrived |
| Performance of the host | Sky1's A720 is a slower build host than a desktop x86 machine, and QEMU TCG on x86 slower still. A small compiler helps here: it does far less work per file than clang |

## Open

- **Measure what the tree asks of a compiler.** Count the C23 features, attributes, builtins and inline assembly the system lane uses, and the assembler directives. This sets T.22's real scope, and it belongs in `evidence/`.
- The support library's scope (V-30).
- Which Vulkan version the conformant implementation targets, and how conformance is tested without a C++ compiler on Valance (V-36).
- Written fresh, or adapted from a permissively licensed compiler (V-32).
- Which compiler builds release images, and the margin that changes the answer (V-33).
- The make dialect, and what replaces the host's Python runners on Valance.
- The UEFI loader is a PE image. Whether the native linker writes PE or a conversion step stays.
- Whether the native compiler is required to build the kernel, or only user code, before AC-17 is claimed. T.18 as written says all of the system lane.
