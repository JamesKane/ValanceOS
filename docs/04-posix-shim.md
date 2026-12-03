# 04. The POSIX shim

Status: draft 0, 2026-11-05. The measurements are real. The design is decided here and unbuilt.

The shim exists for one purpose: to run the clang, LLVM, GCC, and debugging stacks (O-5; the original measurement also included rustc/cargo before the C23 switch). It isn't a Unix personality and it never becomes one. Plan 9 called this APE. VectraOS's D80 states the rule, which Valance adopts:

> POSIX lives only in the guest libc, emulated over native interfaces. Services and their protocols never take or expose a POSIX shape.

## How much is "enough"?

**Measured.** Rather than guess, we listed what these tools import from the C library on this machine ([`evidence/libc-imports`](evidence/libc-imports/)): rustc 1.99 with its LLVM, `rust-lld` and cargo; Fedora's clang 22 and Swift's clang 21 with lld; and LLDB with `lldb-server` and `lldb-dap`.

| Group | Category | rustc | cargo | clang, lld | LLDB | Union |
|---|---|---|---|---|---|---|
| **Pure** | alloc | 6 | 5 | 4 | 5 | 6 |
| | string, sort, conversion | 28 | 26 | 28 | 28 | 38 |
| | math | 28 | 2 | 30 | 26 | 34 |
| | ctype, wide char, locale | 51 | 3 | 16 | 15 | 52 |
| | stdio | 31 | 26 | 30 | 27 | 53 |
| | error, getopt, log | 4 | 4 | 4 | 10 | 12 |
| **OS-facing** | file | 66 | 60 | 47 | 47 | 85 |
| | memory mapping | 11 | 9 | 8 | 8 | 18 |
| | poll, pipes | 3 | 3 | 9 | 7 | 13 |
| | time | 11 | 11 | 9 | 10 | 16 |
| | threads | 37 | 36 | 18 | 22 | 44 |
| | process, environment | 57 | 36 | 35 | 40 | 61 |
| | signals | 18 | 8 | 12 | 13 | 19 |
| | dynamic loading | 6 | 6 | 6 | 6 | 6 |
| | network | 24 | 22 | 8 | 20 | 28 |
| | identity | 6 | 8 | 3 | 11 | 14 |
| | **terminal** | **1** | **3** | **1** | **12** | **12** |
| | debug | 3 | 1 | 2 | 5 | 6 |
| | unclassified | 19 | 6 | 11 | 11 | 22 |
| | **Total** | **410** | **275** | **281** | **323** | **539** |

So the whole set is **539 symbols**: 195 pure, 322 OS-facing, 22 unclassified. For comparison glibc exports several thousand (from memory).

Read these numbers with care:

- It is a **ceiling on names, not a measure of use**. A binary imports symbols on paths it never takes.
- It counts **two clang builds**, so it overstates one configured clang.
- It is glibc on x86-64. Names such as `__fprintf_chk` and `__isoc23_strtol` are glibc spellings, which inflates stdio and string.
- Rust programs on the native `std` port ([12](12-toolchain.md)) don't go through libc at all, except where crates call `libc` directly, which rustc's driver does. So the rustc column shrinks by an amount not yet known.
- Linking libc++ rather than libstdc++ changes the set a little.

Three results matter more than the total.

**1. The no-terminal rule is nearly free for compilers.** rustc and clang import exactly one terminal symbol, `isatty`. Cargo adds `tcgetattr` and `tcsetattr`. All the pty and job-control symbols, `posix_openpt`, `grantpt`, `unlockpt`, `ptsname_r`, `tcgetpgrp`, `tcsetpgrp` and `cfmakeraw`, are LLDB's alone. LLDB's optional dependencies are switchable at configure time (`LLDB_ENABLE_LIBEDIT`, `LLDB_ENABLE_CURSES`, `LLDB_ENABLE_PYTHON` and others in `LLDBConfig.cmake`), and `PseudoTerminal.cpp` is guarded by `LLDB_ENABLE_POSIX`. See P.11.

**2. `fork` is a fallback.** `llvm/lib/Support/Unix/Program.inc` calls `posix_spawn` under `HAVE_POSIX_SPAWN`, and reaches `fork()` only otherwise. Rust's `std` has the same shape, and a native port avoids the question. Only LLDB's server-side process launch depends on it, and that isn't ported (P.13).

**3. `dlopen` is essential.** rustc loads procedural macros as shared objects, so a dynamic loader can't be dropped (P.14). This is the shim's largest single piece of real engineering.

## Shape

```text
 clang, lld, LLDB, cargo          rustc
        │                           │
  libc++ / libunwind                │
        │                           │
 ┌──────▼───────────────────────────▼──────┐
 │ vlibc                                    │
 │  pure half:  llvm-libc entrypoints       │  string, math, stdio, ctype
 │  OS half:    vposix, in Rust, on vcore   │  files, threads, spawn, dlopen
 └──────────────────┬───────────────────────┘
                    ▼
                  vcore  →  qos  →  kernel
```

- **P.1** The shim is a library, `vlibc`, linked only into guest programs. It MUST be built on `vcore`, and MUST NOT call the kernel by any other route.
- **P.2** No service, driver, first-party tool or SDK crate MAY link `vlibc`. The build MUST fail if one does (AC-22).
- **P.2a** Mesa is the one exception. It needs threads, a C library and dynamic loading, and it runs in every domain that uses the GPU, including first-party applications and the Renderer. It links a named `gpu` profile of `vlibc`, with its own short symbol list and no files, sockets, signals or spawn. A process with this profile is still a native program. The owner accepted this over moving the driver out of process (V-20, closed).
- **P.3** No native interface MAY take or expose a POSIX shape: no `errno` codes, signals, sockets, numeric ids, or `ioctl` in an interface, wire format or manifest (VectraOS D80).
- **P.4** Every symbol MUST be on a checked-in list, with the tool that needs it. Adding one needs a named reason. There is no general POSIX conformance target. Anything not listed fails at link time, not at run time.
- **P.5** Guests get nothing natives lack (principle 11). If a guest needs something, it is added to `vcore` first.

The pure half is decided, not settled (V-7). llvm-libc is the recommended base because its `entrypoints.txt` selects functions one at a time, which is exactly "unused code removed" (O-9). It ships with the LLVM we must port anyway, and NeoVectra's ADR-0033 reached the same place. The alternatives are writing the pure half in Rust, as todhchai did in Swift with differential tests against glibc, or `relibc`. Whichever is chosen, its differential tests against glibc are worth copying.

## Mappings

Most of the OS-facing half is a table of small translations.

| POSIX | Over | Notes |
|---|---|---|
| File descriptor | A per-process table in `vlibc`, of `vcore` handles | Integers exist only here |
| Paths, `open`, `stat`, `readdir`, `rename` | The domain's namespace, through `vcore::store` | Semantics in P.9 |
| `cwd`, `umask` | Kept inside `vlibc` | Global state stays in the guest (C.7) |
| `read`, `write`, `pread`, `lseek` | `Stream` and Store sessions | |
| `mmap` of a file | Pager-backed Memory (Q-13) | Private and shared |
| `mmap` anonymous, `mprotect` | Q-16, Q-15 | |
| `pthread_*` | `vcore::thread`, `sync` | TLS by the ELF model, Q-18 |
| `posix_spawn` | `vcore::spawn` | `fork` isn't offered (P.7) |
| `waitpid` | A Domain's exit notice, as an exit string (R.13) | |
| Signals | P.8 | |
| `poll`, `ppoll` | `vcore::wait` | `epoll`, `eventfd` and `inotify` listed only if required |
| Sockets, `getaddrinfo` | `vcore::net` | P.10 |
| `getenv`, `environ` | Copied from the start record | Data only |
| `getuid`, `getpwuid_r` | One user. Name and home from Session Authority | `getuid` answers a constant |
| `isatty` | Always false | P.11 |
| `clock_gettime` | The clock page (CDS 3.9) | |
| `getrandom` | The system's entropy (Q-22) | |
| `sysconf`, `get_nprocs` | The start record | |

### Processes

- **P.6** `posix_spawn` and `posix_spawnp` MUST work, with the file actions the tools use: `addclose`, `adddup2` and `addopen`. Unlisted attributes fail with `ENOTSUP`.
- **P.7** `fork` MUST NOT be implemented. Linking it is permitted, because binaries import it on dead paths, and it returns `ENOSYS`. A tool found to need it gets patched. `exec` in place is provided only if measured to be needed: rustc's and cargo's uses are `exec` of a replacement process, which can be spawn-and-wait.

### Signals

- **P.8** Signals are emulated inside `vlibc` over notes and fault delivery. `sigaction`, `sigprocmask`, `sigaltstack` and `kill` of a child work for the cases the tools use: `SIGINT` from `interrupt`, `SIGSEGV` on a guard page for stack-overflow reporting (Q-14), `SIGPIPE` as an error return. Handlers run at safe points, except for faults. There is no `SIGTSTP`, `SIGTTIN` or job control. `SIGCHLD` arrives from the loop, if at all.

### Files

Build tools care about precise file semantics more than they care about the API. These are the behaviours the Store has to support, and the reason symbolic links exist there at all.

- **P.9** The shim MUST provide, with these guarantees:
  - atomic `rename`, including replacement of an existing file;
  - `O_EXCL` creation, `O_APPEND`, sparse `ftruncate`;
  - nanosecond `mtime` that changes on every content change, as cargo's fingerprints and every incremental build rely on;
  - symbolic links (S.20);
  - `link`: hard links are refused with `EPERM`, and cargo falls back to a copy (from memory; confirm on port);
  - `flock` on one file between guests, since cargo locks its build directory;
  - `fsync` as a `Durable` commit (S.15);
  - `O_DIRECTORY`, `openat` and its family, `getdents` through `readdir`.

  File modes are stored as an attribute and reported, and confer nothing. Execute bits are honoured only as a hint to the shell.

### Network

- **P.10** Sockets exist only for what the tools use: outbound TCP for cargo and git, loopback TCP for LLDB's gdb-remote, and `getaddrinfo`. A socket is an emulation on `vcore::net`, and it needs a network grant like anything else. There's no `AF_UNIX` unless a tool proves it necessary, and no raw sockets. `socketpair` is a pair of Streams.

### Terminals

- **P.11** `isatty` MUST return false on every descriptor. `tcgetattr` and `tcsetattr` MUST fail with `ENOTTY`. Tools therefore disable colour and progress bars by their own existing logic, with no patches: this is the same path they take writing to a file. `posix_openpt`, `grantpt`, `unlockpt`, `ptsname_r`, `tcgetpgrp` and `tcsetpgrp` MUST NOT be present. LLDB's client is configured with `LLDB_ENABLE_LIBEDIT=OFF` and `LLDB_ENABLE_CURSES=OFF`, and a target's standard streams are Streams given at spawn ([08](08-command-environment.md), [12](12-toolchain.md)). Any tool that needs a pty is out of scope (O-10), and it is a patch or a non-goal, never a shim feature.

### Debugging

- **P.12** `ptrace` MUST NOT be emulated. It is a set of Unix assumptions: the debugger as parent, signals as events, and a stopped-process state machine.
- **P.13** `lldb-server` MUST NOT be ported. A first-party Rust stub, `debugd`, speaks gdb-remote on the Debug right (Q-12), so stock LLDB attaches with no client change ([12](12-toolchain.md), T.10). That removes `ptrace`, `process_vm_readv`, `personality`, the launch-side `fork` and the pty set from what the shim must even consider. Porting a backend was the alternative: FreeBSD's plugin is about 3,200 lines of `.cpp` (**Measured**), on top of a 147 MB C++ server.

### Dynamic loading

- **P.14** `vlibc` MUST include an ELF loader offering `dlopen`, `dlsym`, `dladdr`, `dlclose`, `dlerror`, `dl_iterate_phdr` and `__tls_get_addr`. It is needed by rustc for proc macros, by `libunwind` for tracebacks, and by Mesa if it is loaded dynamically. One TLS model and no symbol versioning, per NeoVectra's D20 direction. Lazy binding isn't offered.

## What is deliberately absent

| Absent | Consequence |
|---|---|
| `fork` | Patched or unsupported |
| ptys, `termios`, job control | No `vim`, `tmux`, `htop`, `ssh -t` |
| `ptrace` | `strace` doesn't port. LLDB and GDB attach through `debugd` |
| `AF_UNIX`, raw sockets, `ioctl` on devices | Device tools don't port |
| `/proc`, `/dev`, `/sys` as Linux has them | Tools reading these need a patch. LLVM's `sys::getHostCPUName` and similar paths use the start record |
| uids, setuid, `chown` as authority | Nothing elevates |
| System V IPC | `shm_open`, `shmget` and friends are absent unless a tool proves it needs them |

- **P.15** A guest MUST run in a domain with only the capabilities its user gave it: typically a project directory, a toolchain directory read-only, and perhaps a network grant. A build can't read `$HOME` unless given it. So a hostile `build.rs` or proc macro has limited reach. That is a real improvement on Unix, and it costs nothing extra here. [12](12-toolchain.md) says how a developer's session sets this up.

## Budget and growth

NeoVectra's `10-after-posix` and Managarm's history (noted there) agree: POSIX pulls hard, and each port makes the personality more central. Three guards:

- **P.16** The symbol list MUST be reviewed at each milestone. Its size is a tracked number with a stated budget: **no more than 450 symbols** *(prov.)*, after removing glibc spellings and dead imports.
- **P.17** A proposal to add a port outside the toolchain set MUST state what it pulls in. "Run more Unix software" isn't a goal of this shim. O-5 can be changed by the owner, and by nothing else.
- **P.18** Eventually, a scripted developer's day on Valance should start as few guests as possible (NeoVectra 10 §8). Native `rc`, editor, version control and debugger front ends count towards this. Rust compilation itself stays a guest indefinitely.

## Open

- Pure half (V-7).
- Which of the 22 unclassified symbols are real, including `makecontext` and `setcontext`.
- Measure a static trimmed clang and rustc to replace the ceiling above with a floor. Run them under `ltrace`-style interception on a real build for a list of what is actually called.
- Does anything in the tools require `SIGSEGV` handling beyond a clean exit?
- Cargo over the network ([12](12-toolchain.md), V-18).
