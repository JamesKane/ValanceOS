# 03. The core library

Status: draft 0, 2026-11-05. Decided here. `vcore::session` and `vcore::wait` are built and run on the fake kernel, and everything else is unbuilt. Names and signatures are sketches.

`vcore` is what `libc` is on Unix: the layer every native program stands on. It is written in freestanding C23 (`-std=c23`), and it rejects C's PDP-11 heritage (O-4).

"Rejects" has a specific meaning. It doesn't mean avoiding the C language. It means that assumptions C baked in, about a single CPU, a teletype, a seeking disk, a trusted user and a flat address space, appear nowhere in a native interface.

## What the heritage is

Each row is an assumption that made sense in 1972, what it costs now, and what replaces it.

| Inherited | Why it was reasonable | What it costs now | Replacement | Clause |
|---|---|---|---|---|
| NUL-terminated strings | Saved a byte on a 64 KiB machine | Overflows, O(n) length, no embedded zero | `&str`, `&[u8]`; length always travels with data | C.3 |
| `char` is a byte is a character | ASCII teletype | Mojibake, locale bugs | UTF-8 only. Graphemes are in `vcore::text` | C.4 |
| `int`, `long` sized by the machine | Portable across word sizes | Truncation, a different ABI per platform | Fixed widths. `usize` only for sizes and indices | C.5 |
| Sentinels: `-1`, `NULL`, `EOF` | Cheap in a register | Unchecked failure | `Result`, `Option` | C.6 |
| `errno` | One global on a single-threaded machine | Thread-local hack, loses context | Typed errors per interface | C.6 |
| Global heap, `malloc` that "can't" fail | Tiny programs | Overcommit, no quotas, OOM killers | Explicit, fallible allocators; quota-charged | C.8 |
| The file descriptor, a small integer naming anything | Elegant on one machine | Untyped, reused, ambient, racy | Typed capabilities | C.9 |
| Everything is a byte stream | Teletypes and tapes | Framing rebuilt everywhere | Typed sessions, with byte streams as one type among them | C.10 |
| `fork` and `exec` | Cheap on a swapping machine with 64 KiB | Copies authority by default, breaks threads | Spawn with an explicit grant list | C.17 |
| Signals | Interrupts for user code | Async-unsafe, unusable with threads | Events in the one wait; notes | C.13 |
| Blocking calls, one at a time | One CPU, one disk | Thread per wait, no batching | One wait, completion rings | C.11, C.12 |
| Process-wide state: cwd, umask, environment, locale, stdio buffers | One program, one user | Data races, spooky action | Explicit values, passed in | C.7 |
| Numeric uid and gid, `rwx` bits | A shared departmental machine | Confused deputies; every program has all the user's rights | Capabilities with rights; AppIdentity | C.18 |
| One global file tree | One disk pack | Ambient authority, name squatting | Per-domain namespaces | C.19 |
| `time_t`, seconds, wall clock by default | Line-printer timestamps | Jumps, leap seconds, 1-second resolution | Monotonic `Instant` in ns; separate `UtcTime` | C.14 |
| `setjmp`, `longjmp` | Error handling without exceptions | Skips cleanup, breaks invariants | `Result`. `panic=abort` in services | C.6 |
| `volatile`, memory as one flat array of bytes | One CPU, no caches to speak of | Data races, wrong barriers, UB in shared memory | Atomics; copy-out from shared memory | C.16 |
| The flat linker namespace, interposition, weak symbols | Simple linkers | Silent collisions, `LD_PRELOAD` as an attack | Static linking by default | C.21 |
| `printf` and varargs | Compact, untyped | Format-string bugs | `core::fmt`, typed | C.3 |
| The terminal as the program's interface | A teletype was the interface | In-band control codes, `termios`, ptys | Text windows ([08](08-command-environment.md)) | C.20 |
| `fsync` as the only durability word | Disks with no caches | Nobody knows what is durable | Transactions with stated durability ([05](05-storage.md)) | C.22 |

## Layers

```text
 ┌ vcore ─────────────────────────────────────────────────────────────────┐
 │ vcore::text   mem   time   fmt         pure: no kernel, builds anywhere │
 │ vcore::cap    wire  ring   session     typed handles, sessions          │
 │ vcore::wait   sync  thread             the one wait, parking, threads   │
 │ vcore::spawn  ns    note   start       domains, namespaces, notes       │
 │ vcore::store  vcore::net   (clients)   sessions to the Store and netd   │
 └──────┬──────────────────────────────────────────────────────────────────┘
        ▼
     qos   (qOS's runtime: syscalls, Lease, Reg, Loan, Ring, Wire)
```

- **C.1** `vcore` MUST be freestanding C23 (`-std=c23`). It MUST NOT depend on `libc`, on POSIX, or on any async runtime (CDS 19.1 generalised).
- **C.2** Low-level syscall and shared-memory primitives in `vcore` MUST be confined to named modules with stated invariants, and audited as the kernel's arch layer is. Higher layers MUST NOT issue raw syscalls directly.

## Text and data

- **C.3** Every buffer MUST carry its length. No interface takes or returns a terminated string. Formatting is `core::fmt`. There is no varargs ABI.
- **C.4** Text is UTF-8, validated at the boundary, as in NeoVectra's ADR-0013. An interface taking text takes `&str`. Bytes that aren't known to be text are `&[u8]`. Names in the Store are UTF-8 (S.19). There is no locale: formatting for a human is an explicit call taking an explicit language.
- **C.5** Wire and storage formats MUST use fixed-width little-endian fields. `usize` MUST NOT cross a domain or reach a disk.

## Errors

- **C.6** Every fallible operation MUST return `Result` with a type specific to the interface, following CDS's tiers: an object failure is typed and local (CDS 6.8), and only corruption ends a session (CDS 6.9). `Refused::Gone` and its peers from `qos` MUST be preserved, never flattened to one integer. Services run `panic=abort`, and a panic follows the service's stated failure behaviour (CDS 19.4).

## State

- **C.7** `vcore` MUST NOT hold mutable global state visible to callers. There is no current directory, umask, locale or process-wide environment. A program's start record ([below](#the-start-record)) provides values, which the program passes on explicitly. Thread-local storage MAY hold the runtime's own bookkeeping only.
- **C.8** Allocation MUST be fallible at the interface. `vcore::mem` offers a general allocator and an arena. Collections from `alloc` are used through `try_reserve` and fallible wrappers (AbyssBSD ADR-0002). A domain's memory is charged to its quota, and exhaustion returns `QuotaExceeded` to it alone (CDS 5.11). There is no overcommit promise.

## Handles and sessions

- **C.9** A capability MUST be an opaque, typed handle struct. Types don't cross a domain: a received capability is claimed, and a mismatch hands it back (qOS 04). Raw integer handle numbers MUST NOT be exposed above `vcore`.
- **C.10** `vcore::session` implements CDS §6 once, for every service. Byte streams are one session type (`Stream`), used for pipes, text windows and network connections. A service with a stable interface defines it with `#[interface]` (CDS 6.21).

  **Measured on the host, 2026-12-03:** `lib/vcore/test_session.c` searches every state of a client and a service session sharing one cell each way, and holds both to a ledger of its own. It found that a `destroy` refused for a full queue had already removed the object: the service never heard of it, and asking again said `Gone`. It's fixed. `fail` had the same order and is fixed too, but the search didn't find that one: only a client's `fail` can be refused, the client never fails anything there, and only a scripted case in `test_vcore.c` holds it, outside the seeded-flaw check.

  | Shape | What's in it | States |
  |---|---|---|
  | `deep` | Overflow, Reset, calls and failure on one object | 47,528 |
  | `merge` | State and Accumulate sharing a slot | 2,621 |
  | `client` | A client that fills its own queue, over two objects | 33,193 |
  | `wide` | Races between two objects | 375,045 |
  | `quota` | A service that refuses what a client created, while its queue fills and overflows | 116,019 |
  | `service` | A service that creates and destroys objects while its queue fills | 89,802 |
  | `nested` | An object made under one the service fails | 18,030 |
  | `orphan` | An object made under one the service destroys | 3,014 |

  The `service` shape found that overflow dropped the announcement of an object a service had made, so the client never heard of it. Overflow now keeps creations and destructors, and one with no room is refused with `WOULD_BLOCK` (V-38).

  Three later shapes found two more defects. A creation under an object the receiver had just failed or destroyed was discarded without its ID being counted, and a later message on it closed the session. A header bit now marks creations (V-39). A call in flight to a refused object was answered `Gone`, not with the creation's reason, which the creator now puts there itself (V-40).

  The search also found a defect in V-40's first form: overflow, which frees places without sending anything, left a held refusal unqueued and the session reading nothing for good.

  The search catches all 34 seeded flaws. Every state reached is also audited: the sessions as the code left them and as rebuilt from the state's bytes must have the same future. The run takes about 15 seconds and about 150 MB here, and about 110 seconds and 260 MB under AddressSanitizer and UBSan with clang.

  **What it doesn't cover.** Peers are honest and every message is one cell. No message carries a CapRef, so releasing the refs of a discarded message (CDS 6.11) never runs. There's one State key. Only the client makes an object under another, one level deep, the client has room for every object the service makes, and only the service fails objects. Only the service refuses, so two sides holding a refusal at once isn't searched, and they can stop for good ([14](14-decisions.md)). What a forged creation does is held by scripted cases in `test_vcore.c`, outside the seeded-flaw check; each of their guards was removed once and a case failed. The shapes aren't a product.

  **Properties no seeded flaw has fired,** so nothing shows that they can: those on slots, queue counts and the object table; a queue that never drains; messages that were never sent arriving at either side; a creation arriving twice, under the wrong object or under a failed one, or discarded for no reason; a service that loses an object, can't adopt one, can't send a refusal or has no place for a reply it owes; State going backwards; Accumulate delivering too much; and the coverage checks.

## The one wait

The strongest single finding of the NeoDarwin API study (F-201, F-203) was that applications want one wait covering everything. Every wrapper library exists partly to rebuild it.

- **C.11** Long operations MUST be submitted and completed through rings, with batching. A blocking form MAY exist as a thin wrapper that waits for one completion.
- **C.12** `vcore::wait::Loop` MUST wait on Signals, session readiness, timers, cross-thread wakes, notes and completions together, with an absolute deadline. It builds on qOS's `wait` (Q-5). Modes are `Poll`, `Wait` and `WaitUntil(Instant)`. There is no main thread: any thread may run a loop, and a program may run several.

**Measured, on the fake kernel, 2026-11-05:** `Loop` takes Signals, anything else a WaitSet can watch, sessions, timers, cross-thread wakes and notes, in all three modes. `lib/vcore/tests/wait.rs` runs it, and `docs/evidence/wait/mutants.py` breaks it thirteen ways, each of which a test has to catch. Allocation is measured for `Timers` only: the fake kernel allocates inside its own calls, so a whole `Loop` can't be measured here. Completions are still a Signal plus the program's own ring.

- **C.13** Asynchronous events MUST arrive as loop events at a point the program chose, the way qOS delivers `Quiesce`. Nothing interrupts a thread with code it didn't ask to run. A fault with no handler ends the domain (Q-14).

`async` is a question of taste, not of mechanism. `Loop` is a completion source, so a small executor can sit on it. Decided: `vcore` exposes `Future`-compatible completions and contains an optional single-threaded executor of a few hundred lines. `tokio` isn't used in first-party code (it has no port, and carries assumptions about `epoll`-style readiness).

## Time

- **C.14** `Instant` is nanoseconds on the system clock of CDS 3.9, readable with no system call. Timers take absolute deadlines with a leeway. `UtcTime` is separate, comes from the time service (G.17), may jump, and MUST NOT be used for timeouts. Durations are `u64` nanoseconds.

## Threads and synchronisation

- **C.15** `Mutex`, `Condvar`, `Once` and channels MUST take no system call uncontended. Contended waiters park on a per-thread Signal, in a parking-lot structure in user space (Q-19). Priority donation follows SchedContext semantics when those exist (Q-7).
- **C.16** Shared memory is reached through `qos`'s copy-out types, and through atomics with stated orderings. `vcore` offers no `volatile`-like abstraction. Thread creation states an intent (latency, throughput, background) which maps to a SchedContext (Q-7, Q-18).

## Domains and namespaces

- **C.17** `vcore::spawn` creates a domain from an image, with an explicit list of what the child receives: named capabilities, namespace, arguments, and text streams. A child receives nothing by default. There is no inheritance (Q-1, Q-17). This is the same operation as Session Authority's spawn, called with less authority.
- **C.18** `vcore` has no concept of user or group. Rights are on capabilities. Who the user is matters only to Session Authority, and to programs it tells.
- **C.19** Each domain has a namespace: a table from names to capabilities, owned by that domain and built by its parent ([08](08-command-environment.md)). The kernel doesn't know about it. A name confers nothing beyond the handle it resolves to.
- **C.20** Program output is a `Stream` with no control codes. `isatty` has no native equivalent ([08](08-command-environment.md)).

### The start record

A new domain receives one bootstrap Endpoint, which is what qOS's `spawn` gives, and reads one versioned, length-prefixed record from it. Capabilities in that record arrive in replies (Q-3):

| Field | Meaning |
|---|---|
| `abi` | Record version |
| `args` | Argument strings, UTF-8 |
| `caps` | Named capabilities, claimed as `Received` values (CDS 4.8) |
| `ns` | Initial namespace |
| `env` | Plain data for the program. Confers no authority (CDS 1.3) |
| `streams` | Standard text streams, if any were given |
| `clock` | The read-only clock page (CDS 3.9) |
| `identity` | AppIdentity, attested |
| `cpu` | Feature flags, core classes, page size |

## Linking

- **C.21** Native programs link `vcore` statically (V-17). The stable interfaces are the kernel ABI and session wire formats, not library symbols. The SDK's C ABI (U.17) is the only dynamic library interface a native program sees. There is no other loader: the guest one went with the shim ([04](04-posix-shim.md)). This keeps symbol interposition out of every program.

## Durability

- **C.22** `vcore::store` exposes transactions with a stated durability (S.15), never a bare "flush".

## Relationship to a C library

Standard C and POSIX libraries carry Unix-flavoured global state: `errno`, `FILE*`, `environ`, and a current directory. Valance has no such library. The earlier plan kept one, `vlibc`, for guest compilers. That plan is retired ([04](04-posix-shim.md)), and the compiler is now a native program built on `vcore` like everything else ([12](12-toolchain.md)).

So `vcore` is the only layer a program stands on. The native compiler ships a support library for the calls a compiler emits on its own. How far that library goes into ISO C is open (V-30), and whatever it holds, it carries none of the state above.

- **C.23** Every program on Valance MUST stand on `vcore`. Applications MAY use `vl::*` above it. No POSIX interface and no POSIX global state exists anywhere on the system (O-5).

## Prior art

| Source | Taken |
|---|---|
| NeoVectra `libvx` (09) | The layer shape and the "one-hop rule". Its "POSIX beside, never under" is no longer taken, since there is no POSIX beside either. Its 9P-first transport is not taken: sessions are native rings |
| NeoDarwin study, through `AbyssBSD-api-learnings` | One wait, no main thread, absolute deadlines, handles with generations, errors as values, budgets as numbers |
| Fuchsia `fdio` | Was the model for the shim: a deliberately incomplete POSIX beside native handles. Not taken since O-5 was revised |
| AbyssBSD ADR-0002 | Fallible use of `alloc` |
| qOS 04 | Copy-out, `Wire`, claim on receipt |

## Open

- Does `Loop` stay a thin wrapper over `wait`, or does a large service need its own ready list (Q-5 says open)?
- How large is `vcore` allowed to be? Set a budget when a first version exists.
- Stack size and guard policy for threads, once Q-16 is answered.
