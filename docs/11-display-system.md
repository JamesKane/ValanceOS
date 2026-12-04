# Capability Display System: specification

**Status:** Draft 0.4, 2026-11-05: Valance port of Draft 0.3. Nothing here has been implemented or measured.
**Origin:** CDS Draft 0.3 specification. Clause numbers are unchanged. Every change made in the port is listed under "Port notes" below.
**Target kernel:** qOS, merged into Valance ([02](02-kernel-contract.md), [`kernel/`](kernel/README.md)), itself a draft that has not run on hardware. Reference board: CIX Sky1 (Immortalis-G720 GPU, Linlon-D6 display). Second boards: Qualcomm SC8280XP (Q8B) and SpacemiT K3.
**Working name:** Capability Display System (CDS). The name and the `cds.` prefix are placeholders.
**Evidence base:** [`research/wayland/report.md`](research/wayland/report.md), with its notes beside it.

## Port notes

CDS is Valance's desktop shell layer. It is ported whole, because it is the most complete document the project has. This list is every change from Draft 0.3:

| Where | Change | Why |
|---|---|---|
| Header, links | Paths updated | The report moved to `research/wayland/` |
| 1.2 | Pointer added to the SDK | The non-goal stands, and [07](07-sdk.md) supplies the drawing API outside CDS |
| §3 | Re-audited at the merge: statuses updated, "State at merge" added | qOS moved after the Draft 0.2 audit |
| 3.1 to 6.1 rows, AC-15, D-2, D-15 | Status only | Same |
| 10.8, 16.1 | Notes added | Only a parent can kill a domain |
| 6.21 to 6.28 | Note added | §6 is promoted to the whole system ([01](01-architecture.md)) |
| 6.15 | Note added | Overflow never drops what makes or ends an object (V-38) |
| §6 header, 6.10 | Creation mark and a note | A receiver has to know a creation it discards (V-39), and a refused one's reason has to reach its requests (V-40) |
| 8.28 | Overridden | The owner replaced Mesa with a first-party GPU stack on 2026-12-03 (V-31) |
| 17.7, 17.8 | New clauses | No terminal protocols ([08](08-command-environment.md)) |
| 17.6 | Note added | `winit` and `wgpu` aren't first-party dependencies. Since O-5 was revised they can't be guest ports either: see [12](12-toolchain.md) |
| 19.10 | New clause | Dependency policy |
| Implementation language | Switched from Rust to modern C23 (2026-12-03, V-27) | `../klinux` spike results; Rust-specific idioms in older clauses (`#[interface]`, `forbid(unsafe_code)`, crates) translate to C23 headers, ops structs, and `-Wall -Wextra -Werror -Wswitch-enum` |

Decisions D-1 to D-15 keep their numbers here. Project-wide decisions use V-numbers in [14](14-decisions.md).

## 0. How to read this document

CDS is the display, input and desktop-integration layer for a capability-based microkernel OS. It is written in modern C23 and uses Vulkan for composition. It does what Wayland does, but it is built on native kernel IPC.

The key words MUST, MUST NOT, SHOULD, SHOULD NOT and MAY are used as in RFC 2119.

**Numbered clauses** such as **7.3** are normative. Once a draft is accepted, their numbers are stable: retire a clause rather than reusing its number.

**Complaint IDs** such as `PRO-01` refer to the register in [Appendix A](#appendix-a-complaint-register-and-traceability). Every complaint is traced to the clauses that answer it.

**Maturity tags** say how much evidence stands behind a design:

| Tag | Meaning |
|---|---|
| *[Proven]* | Runs in production elsewhere in substantially this form |
| *[Adapted]* | Combines or changes proven designs; the combination is untested |
| *[Novel]* | No precedent found in the research; treat as a hypothesis |

**Provisional numbers** are marked *(prov.)*. They are starting points to be replaced by measurement, not findings.

## 1. Scope

### 1.1 Goals

1. Keep Wayland's transaction model: clients render into their own buffers, then atomically commit immutable content updates.
2. Replace ambient authority with capabilities. A process can do only what its handles allow.
3. Define the privileged desktop functions in the base system. These are capture, injection, accessibility, hotkeys and consent, which Wayland left for each desktop to fill in differently.
4. Survive failure. Losing the compositor, window manager or GPU is a normal, specified event.
5. Give application developers one behaviour to target, not a matrix of per-desktop differences.

### 1.2 Non-goals

- Running existing Wayland or X11 clients natively. They are supported through a bridge (§17).
- A 3D scene graph. Fuchsia built one, replaced it with 2D layers, then removed it.
- Exposing global screen coordinates to applications.
- A rendering API. CDS moves buffers; clients draw with Vulkan or anything else. Valance's first-party drawing APIs are part of the SDK ([07](07-sdk.md)), not of CDS.

### 1.3 Rejected dependencies

No component of the native stack may depend on the items below. They may appear only inside the compatibility bridge (§17).

| Rejected | Replaced by |
|---|---|
| D-Bus, bus names, message broker | Typed sessions between capability holders (§6) |
| xdg-desktop-portal | Grants and powerbox pickers (§5) |
| systemd, logind, elogind, seatd | Session Authority (4.1) |
| PipeWire | Capture sessions (§15) |
| udev, evdev codes | Input services and USB HID usages (§11) |
| Linux DRM uAPI, dma-buf, syncobj, `dev_t` | Allocator, Frame Pools and memory timelines (§8) |
| File descriptors, `SCM_RIGHTS`, Unix sockets | Capabilities over qOS Endpoints and Rings (§3) |
| Environment variables or well-known paths as authority | Handles passed at spawn (§5) |
| XML protocol files and scanner output | Rust-defined interfaces (6.21–6.22) |
| XKB text keymaps | Native binary keymaps (§11) |

## 2. What is kept from Wayland, and what is replaced

| Wayland property | Decision | Reason |
|---|---|---|
| Compositor is the display server | Keep | Removes the X11 middleman |
| No rendering API; client-allocated buffers | Keep | Lets clients use any renderer |
| Double-buffered state with atomic commit | Keep | The central win |
| Content update queues with constraints | Keep as the only model | Entered Wayland's core text only in 2026; start from that end state |
| Client-chosen object IDs | Keep, widen to 64 bits, never reuse | Keeps creation pipelined and removes destruction races |
| Per-connection object table | Keep | Already behaves like a capability list |
| Registry of globals | **Replace** | Ambient authority and removal races |
| Fatal-only errors | **Replace** | Benign races kill clients |
| Unbounded buffering, no flow control | **Replace** | Slow peers cause memory growth or death |
| Untagged out-of-band fds | **Replace** | Generic proxies are impossible |
| XML with semantics in prose | **Replace** | Lifetimes and ordering are not machine-readable |
| Optional-forever extensions | **Replace** | Produces the per-compositor matrix |
| Monolithic compositor per desktop | **Replace** | Every desktop reimplements everything |

## 3. Kernel mapping: qOS

> **Re-audited at the merge, 2026-11-05,** against `kernel/` and `experiments/shape/qos.rs`. The Status column below is current. The text after the table is the original Draft 0.2 audit, kept for its reasoning. "Kernel owner" now means this project.

This section was first audited against `kernel/02-object-model.md`, `04-rust-design.md`, `05-other-boards.md` and `experiments/shape/qos.rs`. qOS offers twelve kernel objects and four behaviours: Call, Signal, Flow and Supply. CDS is built from those, and it asks for no thirteenth object.

qOS's API is a sketch. A "gap" below may mean only that the design has not reached that area yet. The session working on qOS reviewed Draft 0.2, and its verdicts are recorded here. That review is an opinion: none of it has been built or run through the lease checker.

| Clause | CDS needs | qOS today | Status |
|---|---|---|---|
| 3.1 | Session transport | Endpoint (`call`, synchronous), Ring (bounded, copy-out `take`), Signal | **Met** (Q-24): `Link` on `Memory<R, Shared>`. Each side writes its own page |
| 3.2 | Wait on many sources | `wait` delivers Lines, Calls and quiesce; the sketch has no Signal event | **Met** (Q-5): WaitSet |
| 3.3 | Memory shared across domains | Memory with coherence state; `attenuate`; loan records | **Met** (Q-2, Q-3, Q-11) |
| 3.4 | Timelines | None, and none needed | **Met in user space** |
| 3.5 | Learn of a peer's death | Callers get `Refused::Gone`; a server is not told when a client dies | **Met** (Q-4): no-senders is a WaitSet source |
| 3.6 | Attested identity | Badge on capability | Partial: accepted, not built (Q-6) |
| 3.7 | Attenuate and revoke | `attenuate`; lease cascade for hardware | **Met**: grants are server objects |
| 3.8 | Quota | Per-domain quota, no kernel heap | **Met**: a Domain holds its own budget; servers count their own |
| 3.9 | Clock and timers | No clock or timer call in the syscall table | **Met** (Q-5): `Clock`, deadlines on `wait`. The idle table still has to keep a timer running (3.9) |
| 3.10 | User-mode drivers | Window, Line, Stream, Lease | **Met**, but see the trust limits in §4 |
| 3.11 | Deadline scheduling | SchedContext named, semantics unstated | Partial: accepted, not built (Q-7) |
| none | Spawn and kill applications | `Own<CanSpawn>::spawn`, `Child::kill` | **Done** (Q-1). Only a parent can kill: see 10.8 |
| none | GPU-to-display buffer flow | Frame pools; `Loan::pass` still needs `Confined` | **Done** (Q-2): `Stream::attach`, many Loans on one Memory |
| 6.1 | Bounded Rings | `Ring` has a capacity and refuses when full; `take` reduces to a slot | **Done** (Q-9) |

### Clauses

- **3.1** A session MUST be built from a pair of Rings, a Signal in each direction, and an Endpoint for moving capabilities (§6). The hot path MUST NOT use `call`, because it blocks the caller.
- **3.2** A service thread MUST be able to wait on Signals, Calls, Lines, quiesce and timers together, across hundreds of sessions.
- **3.3** A receiver MUST be safe if a sender dies, misbehaves or unmaps. Rule 8's loan record supplies this for Masters. A domain-to-domain mapping MUST survive both the owner's death and the owner's unmap until the receiver unmaps it, or a hostile client could fault Scene Core at vblank. Memory therefore needs counted holders, not a single owner (Q-11).
- **3.4** Timelines MUST be memory records (8.21), not kernel objects. qOS's Signal is deliberately payload-free, so a timeline cannot be a Signal, and it does not need to be. The twelve-object count stays honest because a timeline is data, not a kernel mechanism.
- **3.5** A service MUST be told when a client's domain dies, without needing that client to make a call. The kernel cannot see sessions held in Rings, so each session MUST have its own badged Endpoint, and a no-senders Signal fires when the last client capability to it closes, for any reason (Q-4).
- **3.6** A badge is set at `attenuate` by the holder of a mint right and delivered by the kernel on each call. Rings carry no identity, so a session's identity MUST be bound when the session is set up.
- **3.7** Grant revocation MUST be done by the serving component, which fails the object (5.9). No general kernel revocation is required, because capture sessions and similar grants are objects inside a service.
- **3.8** Services MUST count per-session state against a limit set by Session Authority (5.11).
- **3.9** A clock MUST be readable without a system call, in the same domain as vblank timestamps, on every supported board. It MUST NOT stop in any idle state that a present thread permits. qOS incident 10 shows the Sky1 generic timer stops in `_LPI`.
- **3.10** Drivers follow qOS's model. Trust consequences follow rule 9 (see "Trust limits by board" in §4).
- **3.11** Present threads MUST have their own guaranteed budget. Donation across `call` does not help them, because 3.1 keeps `call` off the hot path. The generator's idle table MUST list the vblank Line as a wake source, because on the Q8B vsync sent to a sleeping core missed flips.

### Requests to the qOS design

These are proposals for the kernel contract. Requests from the rest of Valance continue this numbering in [02](02-kernel-contract.md), from Q-12.

| ID | Request | Why | Priority | qOS session's view |
|---|---|---|---|---|
| Q-1 | Runtime creation of Domains, Endpoints and Signals, and a way to kill a Domain | Applications start after boot, and force-close (10.8) needs a kill | **Blocking** | Accepted. Child quota is carved from the creator's, and kill is a right on the Domain |
| Q-2 | Many Loans on one Memory, with per-frame ownership left to a user protocol (see below) | Without this no GPU frame reaches the display on Sky1 | **Blocking** | Accepted, in this shape |
| Q-3 | Capabilities in replies, a `Give` for Memory, Endpoint and Signal, a small number per message, and `attenuate` on those kinds | The sketch's `Rep` is `Wire` only and `Give` covers only Stream | High | Accepted. Stream, Lease, Line and Window stay unduplicable |
| Q-4 | A no-senders Signal on a per-session badged Endpoint | A client using only Rings never makes a failing call | High | Accepted, and this mechanism is its suggestion |
| Q-5 | Clock read, a deadline argument on `wait`, and `wait` covering hundreds of sessions | Pacing, ping and every deadline in this spec | High | Accepted. The many-session wait is open design work and may need a ready list |
| Q-6 | Badge minting and delivery as in 3.6 | AppIdentity rests on it | Medium | Accepted |
| Q-7 | Define SchedContext budget and priority | Present latency | Medium | Accepted, with the correction now in 3.11 |
| Q-8 | *Withdrawn* | 16.14 and 16.15 treat holder death as release, so they need no adoption. qOS's open item concerns restarted providers | | Rejected as written |
| Q-9 | Bounded `Ring`, with checked `take`; bounds on `SharedBuf` and `Buffer` access | 6.1 relies on bounded Rings. A `forbid` crate can reach arbitrary addresses today | High | Found by the qOS session in its own sketch |
| Q-10 | A 64-bit single-copy load on non-snooping memory | A torn read would falsely trip 8.22. `SharedBuf::load` is 32-bit and needs `Snoops` | High | Raised by the qOS session |
| Q-11 | Counted holders on Memory; a mapping outlives the owner's unmap | `Mem.owner` in the checker is single-owner, which contradicts 3.3 | High | Raised by the qOS session |

**Current state.** Designed and tested, with no kernel yet: Q-1 to Q-5 and Q-9 to Q-11. Q-8 stays withdrawn. Q-6 and Q-7 are accepted and unbuilt. Full table, and requests from Q-12: [02](02-kernel-contract.md). *A session's Rings are `qos::Link`: a pair of pages, each written by one side and mapped read-only by the other, which is stronger than 6.1 asks.*

**Q-2 in detail.** `drv_dpu.rs` keeps a three-slot `Flight` that calls `lend` and `retire` each frame. That design meets three problems:

1. **Sky1:** `pass` exists only for `Confined` Masters and the G720 is not one, so a rendered buffer cannot go straight to the display.
2. **Readers:** a Loan has one Master, but one buffer may be read by the GPU, two DPUs and a capture consumer at once.
3. **Cost:** qOS 04 already asks how the Loan table stays cheap, since each `retire` is an SMMU unmap and sync, and suggests "long-lived Loans with a frame protocol on top".

**Decided by the owner:** a Frame Pool (8.16 to 8.20) built from many Loans on one Memory.

- `Loan<I>` stays typed by one instance. Each holder lends from its own Stream, and the kernel's record for a Memory becomes a set of streams.
- Rights can differ per Master: a confined DPU is mapped read-only in the SMMU, which the kernel enforces.
- For GPU pools the CPU still loses the memory. The change to rule 8 is that Masters no longer exclude each other.
- `Quiet<I>` means this memory is out of every address space and flushed, which happens at pool teardown, not per frame. It must also be bound to a specific Loan, which the sketch does not do.

**This must pass the lease checker before it is relied on.** "No Master reaching freed memory" keeps its wording and comes to mean freed only when every member has stopped. That needs `lent` as a set and two Streams, including Sky1's mix where a DPU drains while the G720 goes `Loose`. The new race is a member leaving while others stay. The qOS session expects it to hold but has not run it. *At merge:* it has been run, and holds within the limits under AC-15 below.

## 4. Architecture

### Component diagram

```text
 Applications        IME      AT clients    Remote adapter    Compat bridge
      |               |           |               |                |
      +---------------+-----------+---------------+----------------+
                           | sessions (typed channels)
 +-------------------------v----------------------+     +--------------------+
 | Scene Core  (no GPU driver code)               |<--->| Window Manager     |
 | sessions, surfaces, update queues, input       |     | Decorator, Shell   |
 | routing, focus, capture routing                |     | sandboxed, restart |
 +-----+--------------------------------+---------+     +--------------------+
       | frame plans                    ^ input events
 +-----v---------------+         +------+---------+     +--------------------+
 | Renderer            |         | Input Arbiter  |     | Session Authority  |
 | Vulkan, restartable |         | SAK, routing   |<--->| identity, grants,  |
 +-----+---------------+         +------+---------+     | spawn, trusted UI  |
       | composed buffers               ^               +---------+----------+
 +-----v---------------+         +------+---------+               |
 | Scanout service     |<--------| Input services |    secure plane (trusted UI)
 | modes, planes       |<----------------------------------------+
 +-----+---------------+         +----------------+
       |
 +-----v---------------+         +----------------+
 | GPU driver service  |<------->| Allocator      |
 +---------------------+         +----------------+
```

### Components

- **4.1 Session Authority** MUST own application identity, spawning, grants, consent, login and session lifetime. It replaces portals, logind and the systemd user session. It MUST hold no GPU driver code.
- **4.2 Scene Core** MUST own client sessions, surface state, update queues, focus and input routing. It MUST NOT link GPU driver code or a Vulkan implementation.
- **4.3 Renderer** MUST perform composition with Vulkan. It takes frame plans from Scene Core and passes composed buffers to Scanout. It MUST hold no client channels, no input handles and no capability that reaches storage or the network.
- **4.4 Scanout service** MUST own display modes, planes, atomic flips and output hotplug. It MUST provide a **secure plane** that only Session Authority can write and that always displays on top.
- **4.5 Input Arbiter** MUST receive all input from input services before Scene Core does. It MUST recognise the secure attention key (5.12).
- **4.6 Window Manager, Decorator and Shell** MUST run as sandboxed, restartable clients. They decide policy. They MUST NOT be able to read client buffers unless granted capture.
- **4.7** Drivers MUST be clients of the core's services, not parents of it. Display and input drivers hold their sessions the way Genode's drivers do, so a driver's code size does not enter the Scene Core's trust base. *[Proven]*
- **4.8** System services MUST be domains in the boot manifest, with their grants fixed at build time. Applications are created at runtime (Q-1). `Grants::take` is per-image and generated, so an application MUST instead receive a bootstrap Endpoint and claim its capabilities as `Received` values.
- **4.9** Hardware bring-up order MUST stay with qOS's supply server. CDS drivers see only leases. The supply server and the AML interpreter sit below everything here and are in the trusted base for availability.

### The trust split

The report names "minimal trusted base versus GPU composition" as the largest unknown, because a Vulkan compositor links a large driver into a trusted process. No surveyed system solves it.

**Proposed answer:** separate the state from the rendering. *[Novel]*

| Component | Sees pixels | Sees input | Holds client channels | Failure effect |
|---|---|---|---|---|
| Scene Core | Handles only; never maps them unless required | Yes | Yes | Recovery (16.3–16.7) |
| Renderer | Yes, read-only | No | No | Short visual glitch; clients do not notice |
| Session Authority | Only its own trusted UI | Secure path only | Its own | Session ends |
| GPU service | Can reach all GPU-mapped memory | No | GPU clients only | All contexts lost (16.15) |

What this buys:

- GPU driver crashes, the likely commonest cause of compositor loss, do not disturb clients (16.1).
- A compromised Renderer can read and spoof pixels but holds no route to send them anywhere. The kernel enforces this.
- Trusted UI stays trustworthy even if the Renderer is compromised, because the secure plane bypasses it.

It also fits qOS's rules. Scene Core can be `forbid(unsafe_code)` like any qOS server, while the Renderer cannot, because it links a C Vulkan driver. The split keeps that exception away from client channels and input.

What it costs: one extra IPC hop per frame, with latency that must be measured (§20). If that hop misses the budget, the fallback is to merge the Renderer into Scene Core and accept a Scenic-sized trust base. That choice MUST be recorded in §21.

### Trust limits by board

Under qOS rule 9, whoever owns a Master's translator has that Master's authority. This limits what the trust split can promise, and the limit differs by board.

| Master | Sky1 | Q8B | K3 |
|---|---|---|---|
| GPU | Own MMU, no SMMU | SMMU, but through page tables the GPU service builds | Own MMU (qOS inference) |
| Display | Confined | **Bypass, unconfined** | Own MMU in a shared page |
| USB (keyboards, mice) | Open question | Bypass | No mapping |
| **Result** | GPU service is in the trusted base | GPU service, display driver, and USB and SD drivers are in the trusted base | Every DMA-capable driver is in the trusted base |

So on Sky1 the claim "a compromised Renderer cannot reach other memory" depends on the GPU service's page tables, not on the kernel. If the AS-page split that qOS 01 suggests works on the board, the kernel could own that page and shrink this, though the MCU firmware is unaudited. On the Q8B, the fault isolation verified on the board was with the driver in the kernel; a user-space GPU service that builds the tables owns the translator. The input path's trust follows the USB row, which limits what 5.12 can promise on those boards. K3 is a supported target, but CDS offers no isolation from drivers there, and it MUST say so in its generated confinement table.

## 5. Authority

Most live Wayland complaints come from authority that nobody was assigned. This section assigns it.

### No ambient authority

- **5.1** A client MUST receive its capabilities at spawn, as named handles from Session Authority. No registry, socket path, environment variable or well-known name confers authority.
- **5.2** Each application MUST have a stable **AppIdentity**, assigned by Session Authority from the signed package or manifest and attested by channel badge (3.6). It MUST NOT be self-declared.
- **5.3** A client MUST be able to ask its root object for the status of any interface. The answer MUST distinguish `Granted`, `Requestable`, `Denied` and `Absent`.

### Prefer guardianship to prompting

- **5.4** Where the user's own action selects a resource, the capability MUST be delivered as a result of that action, through a trusted picker (a powerbox) and with no separate permission prompt. Choosing a window in the share dialog is the grant. *[Proven: EWS, Genode]*
- **5.5** Consent prompts MUST be reserved for standing authority that no single gesture expresses, such as background capture.

### Grants

- **5.6** Every standing capability MUST be recorded as a **Grant**: subject AppIdentity, capability, target selector, lifetime and origin.
- **5.7** A target selector MUST be able to name things that do not yet exist, such as "any window of AppIdentity X" or "the output with this EDID identity". This removes the Wayland failure where restore tokens cannot cover a window absent at launch.
- **5.8** Grants MUST be stored by Session Authority, in a specified format, and be listable and revocable by the user at any time.
- **5.9** Revocation MUST take effect immediately. The holder receives a typed `Revoked` failure, not a disconnect of its whole session.
- **5.10** While any capture, injection or input-capture grant is in use, the system MUST show a persistent indicator drawn outside client control.

### Client-funded state

- **5.11** Server-side state created for a client MUST be charged to that client's quota. Exhaustion MUST return a typed `QuotaExceeded` failure to that client and MUST NOT affect others. *[Proven: Genode]*

### Trusted path

- **5.12** A secure attention key MUST be reserved at the Input Arbiter. No client, including the Window Manager, can observe or intercept it.
- **5.13** On that key, Session Authority MUST take over the secure plane and direct input to itself.
- **5.14** Trusted UI MUST be limited to login, passphrases, key operations, grant review and the powerbox. Elsewhere the system relies on guardianship (5.4). The EROS window system work shows this small list is sufficient.
- **5.15** Visual labels MAY supplement this but MUST NOT be the primary defence. EWS and Nitpicker both concede labels can be forged.

## 6. Protocol core

### Sessions and objects

- **6.1** A **session** MUST be a pair of Rings over shared Memory, one in each direction, with a Signal for each. Rings are bounded, which gives flow control by construction, and `take` copies out, which is how rule 12's untrusted input is validated once. Strict ordering holds across every object on a session. *[Adapted]*
- **6.2** A client MAY open several sessions. Surfaces in one atomic group MUST share a session. A session has one dispatcher, and the client library MUST NOT start hidden threads or hold process-wide state. Threads wanting independent queues open their own sessions.
- **6.3** Objects within a session are named by 64-bit IDs. Client-allocated IDs are even and server-allocated IDs are odd, each increasing monotonically. An ID MUST NOT be reused within a session.
- **6.4** Authority that crosses sessions MUST be a capability, not an object ID. Examples are view tokens, activation tokens and import tokens.

### Wire format

```rust
#[repr(C)]        // a qos `Wire` type: no padding, any bit pattern
struct Header {   // 24 bytes, little-endian
    object: u64,  // target object ID
    call:   u64,  // reply correlation; 0 = no reply expected
    size:   u32,  // total bytes including header
    opcode: u16,
    class:  u8,   // Reliable, State, Accumulate (6.13). Bit 7: this makes an object
    refs:   u8,   // count of CapRefs, which lead the body
}
```

- **6.5** Capabilities do not travel in Rings. A sender deposits one over the session's Endpoint and receives a **CapRef**, a session-local number, which then appears in Ring messages. CapRefs lead the message body and are counted in the header, so a proxy MUST be able to forward any message using only the header, with no schema.
- **6.6** Ring cells are a fixed size (64 bytes *(prov.)*), and a message occupies whole cells, up to 64 KiB *(prov.)*. Larger data moves in Memory.
- **6.7** All scalar types, including 64-bit integers and nanosecond timestamps, MUST be first-class. The wire format is the contract; no particular library is.

### Errors

- **6.8 Tier 1, object failure.** Anything a benign race, device loss, policy decision or client logic error can cause MUST fail only the object concerned, with a typed reason. A failed object accepts only its destructor.
- **6.9 Tier 2, session violation.** The session MAY be closed only for corrupt Ring indices or framing, a type-invalid message, or an ID above the allocation high-water mark.
- **6.10** Fallible calls MUST use replies. A new object's ID is usable at once, so requests pipeline. If creation fails, later requests on that ID fail with the same reason. *[Adapted: promise pipelining]* *[Note: a message that creates sets bit 7 of the class byte, and the new ID leads its body after the CapRefs ([14](14-decisions.md), V-39, V-40).]*

This resolves report conflict X-05: Flatland's "error closes the session" stays for corruption, and per-object failure covers everything else.

### Lifetime

- **6.11** Either side MAY destroy an object it owns at any time. A message addressed to a destroyed ID at or below the high-water mark MUST be discarded, its CapRefs released, and any `call` answered with `Gone`. Because IDs are never reused, no zombie table or acknowledgement is required.
- **6.12** Identity shared between parties MUST be mediated by the owning service, which announces destruction to every interested session. Domain death reaches it through 3.5. Fuchsia uses a kernel pair for this; CDS does not need one, because Scene Core sees every party.

### Flow control

- **6.13** Every event MUST belong to one class, declared in its interface:
  - **Reliable:** delivered once, in order.
  - **State:** keyed; a newer value replaces an undelivered older one.
  - **Accumulate:** undelivered values combine, as with relative motion deltas and scroll.
- **6.14** Each session's outbound queue MUST be bounded. State and Accumulate events MUST NOT grow it.
- **6.15** When Reliable events overflow, the service MUST NOT buffer without limit and MUST NOT disconnect. It MUST withdraw input focus, deliver a synthetic reset once the client drains, and mark the client unresponsive. *[Note: a message that creates or destroys an object is never among those dropped, and one with no room is refused with `WouldBlock` ([14](14-decisions.md), V-38).]*
- **6.16** Client sends MUST return a `Result`. Full channels surface as `WouldBlock`, never as a silent drop or an abort.
- **6.17** Commits consume **present credits** granted by the service. A commit without credit fails with a typed error and is dropped. *[Proven: Flatland]*

### Discovery and versioning

- **6.18** Outputs, seats and similar hot-pluggable things MUST be ordinary objects with a `removed` event. After removal, requests return `Gone`. There is no global list to race against.
- **6.19** Versions are negotiated per interface when the object is acquired. The root interface MUST be versionable.
- **6.20** Every interface MUST have a destructor.

### Interface definitions

Interfaces are defined in Rust. There is no XML and no separate grammar. A procedural macro checks each definition at compile time and emits a canonical binary descriptor, whose hash identifies the interface for non-Rust clients.

```rust
#[interface(name = "cds.surface", version = 1)]
pub trait Surface {
    #[pending]                    // joins the next content update
    fn attach(&self, buffer: BufferRef, acquire: TimelinePoint);

    #[pending]
    fn damage(&self, region: Region);

    #[commit]                     // takes all pending state atomically
    fn commit(&self, mode: PresentMode) -> Result<UpdateId, CommitError>;

    #[event(class = State, key = "surface")]
    fn frame_hint(&self, hint: FrameHint);

    #[event(class = Reliable)]
    fn presented(&self, update: UpdateId, feedback: Feedback);

    #[destructor]
    fn destroy(self);
}
```

This sketch is illustrative, not normative.

- **6.21** A definition MUST state, in checkable form: destructors, membership in pending state, errors, reply types, event class and the object's state machine. These are the things Wayland keeps in prose. Message types MUST be qos `Wire` types, and `bool` and enums MUST use a decoder that can refuse.
- **6.22** Generated code MUST exist only at compile time. The repository MUST NOT contain checked-in generated protocol code.
- **6.23** A stable C ABI client library MUST be provided for non-Rust users such as Mesa, Wine and toolkits. It is a consumer of the wire contract, not its definition.
- **6.24** Client to service: the client MUST `call` the deposit and wait for the CapRef before pushing the message that uses it. The call returns first, so ordering needs no further mechanism.
- **6.25** Service to client: the service pushes a message naming a CapRef, and the client collects the capability with a `call`. A service MUST NOT `call` a client, so no client can block a service. This depends on Q-3.
- **6.26** Uncollected deposits count against quota and expire. An unknown CapRef is a Tier 1 failure.
- **6.27** Service-to-service traffic on the frame path uses the same Ring pattern. Scene Core MUST NOT make a blocking `call` from its present thread.
- **6.28** Each session MUST have its own badged Endpoint, used for capability deposit and for death notice (3.5).

*Port note:* this section is now the protocol for every Valance service, not only display ([01](01-architecture.md), A.9). The `cds.` prefix applies to display interfaces only. Changes here are therefore system-wide changes.

## 7. Surfaces and content updates

### Model

- **7.1** A surface accumulates pending state. `commit` MUST atomically turn that state into an immutable **content update** placed in the surface's queue.
- **7.2** Only one update model exists. The legacy Wayland merge behaviour MUST NOT be carried over.
- **7.3** Pending state MUST include buffer, damage, viewport, transform, opaque and input regions, colour description, scale and accessibility delta (§13). Extensions MUST join the same transaction.
- **7.4** An update MAY carry these readiness constraints: `Acquire(timeline, point)`, `NotBefore(time)`, FIFO barrier, and group membership.
- **7.5** A set of updates across surfaces in a session MAY form an atomic group, which applies only when every member is ready.
- **7.6** An update MUST NOT be applied until all its constraints clear. A stuck update MUST delay only its own surface and its own group.
- **7.7** Every update MUST report its outcome by exactly one of `Presented`, `Discarded` or `Failed`.

### Pacing

- **7.8** Each commit MUST choose a present mode: `Fifo`, `Mailbox`, `Timed` or `Immediate`.
- **7.9** Scene Core MUST publish a **FrameHint** per visible surface, with target present time, latch deadline, refresh interval and visibility state. Clients can then start work as late as is safe. Wayland's frame callback gives no deadline. *[Novel]*
- **7.10** Visibility MUST be explicit: `Visible`, `Occluded` or `Offscreen`. In a non-visible state FIFO barriers MUST keep clearing on a slower virtual clock, so a present can never block forever.
- **7.11** `Presented` feedback MUST report actual time, refresh interval, output and flags for zero-copy, tearing and VRR.
- **7.12** Tearing and VRR are client hints in the base protocol. Policy MAY refuse them, and refusal MUST return a reason. Every conforming system MUST implement both where the hardware does.

### Composition structure

- **7.13** Composition is a 2D layer tree. Sub-surfaces in one client use the same update queue rules.
- **7.14** Scene Core MUST choose direct scanout when a surface meets the plane constraints, and fall back to GPU composition otherwise. *[Proven: Android HWC]*

## 8. Buffers, synchronisation and Vulkan

### Allocation

- **8.1** Buffers MUST be allocated through a negotiating Allocator. Each participant (client, Renderer, Scanout, capture consumer) states its constraints before any memory exists. Mapping attributes MUST come from the generated `Visible`, `Snoops` and `Confined` facts, and no client chooses them. *[Proven: sysmem]*
- **8.2** Allocation failure MUST propagate as a typed result to every participant, including which constraint failed.
- **8.3** Formats MUST be expressed as `VkFormat`. Modifiers are opaque 64-bit values that reuse the DRM modifier number space, because hardware vendors already assign those numbers. This reuses numbers only and creates no dependency on Linux.
- **8.4** A device is named by an opaque capability, never by `dev_t` or a path. Multi-GPU preference MUST be expressible from the first version.
- **8.5** An import token MUST permit presenting a buffer without permitting reads of it. *[Proven: Fuchsia RFC-0161]* On an unconfined GPU this rests on the GPU service, not the kernel.

### Synchronisation

There is exactly one sync model: explicit timelines. There is no implicit sync.

- **8.6** Each update's `Acquire` and `Release` MUST be points on timelines (8.21). The client writes acquire timelines and reads release timelines; the compositor does the reverse. Each side maps the other's timeline read-only.
- **8.7** Clients MAY signal their timelines from the CPU, because Vulkan's `vkSignalSemaphore` requires it, and because a memory timeline cannot prevent it. This departs from Android's rule against user-signalled fences. The defence is 8.8 to 8.10, not a ban. It resolves report conflict X-07 and is still unproven. *[Novel]*
- **8.8** The compositor MUST NOT submit GPU work that waits on a client timeline point that has not yet signalled. It latches only updates whose points have been read as reached (8.22).
- **8.9** No compositor thread may block on a client timeline. Hostile values in a timeline MUST have no effect beyond that surface.
- **8.10** A point that fails to signal within a limit (5 s *(prov.)*) MUST fail that update as `Discarded(FenceTimeout)` and mark the surface stalled. The last good content stays on screen.
- **8.11** Release MUST be reported per update.

### Vulkan

- **8.12** CDS MUST register a Vulkan platform extension for surfaces. Its create-info structure takes a capability handle, never a pointer into a client library. This avoids the `VkWaylandSurfaceCreateInfoKHR` trap.
- **8.13** CDS MUST register external memory and external semaphore handle types for Memory capabilities and memory timelines.
- **8.14** WSI SHOULD ship first as a Vulkan layer outside the driver, as Fuchsia does. Mesa's WSI code assumes FDs, so that is the cheaper entry point. *[Proven]* *Port note (2026-12-03):* the reason is gone with Mesa (V-31). In a first-party implementation WSI can be built in, and whether it stays a layer is open.
- **8.15** Each client MUST have its own GPU context from the GPU service, acquired through a capability. Submission MUST go through a Ring to that service. Clients hold no GPU Window, because no Window exists without a Lease, and CSF ring buffers are driver-written in any case.

### Frame Pools

- **8.16** Swapchain buffers MUST belong to a **Frame Pool**. Each Master that may touch a pool holds its own Loan on the shared Memory, made by the holder of that Master's Stream once per Stream lifetime (Q-2). A Stream dies with its lease, so a display power cycle or Scanout restart re-lends, off the frame path.
- **8.17** Per-frame ownership MUST travel on timelines. The frame path MUST NOT call `lend`, `retire`, `map` or `unmap`.
- **8.18** GPU pools MUST NOT be CPU-mapped by clients. Where a Master only reads and is confined, it MUST be mapped read-only. Memory follows each path's coherence: the DPU never snoops, and Sky1's GPU must be treated as non-coherent, whatever `_CCA` says.
- **8.19** Software-rendered clients use a pool mapped Normal non-cacheable on both sides, so there is no cache maintenance a client could skip. Toolkits MUST treat this memory as write-mostly, because CPU reads are slow. The Q8B's stale-pixel fix used the same approach.
- **8.20** When a client dies, its pools MUST stay intact until every Master has stopped, under qOS's loan record. Its last frame stays on screen until the Window Manager replaces it. Pinned memory MUST stay charged to the session, not the dead client, and be visible to the user, since a client's quota cannot return while a `Loose` Master holds its memory. Scan-out memory limits, such as contiguous and below 4 GiB on the Q8B, MUST be met from a pool reserved at boot.

### Memory timelines

Mali CSF sync objects are already plain memory records that the GPU reads and writes, so the hardware's own format serves here and no kernel object is required. *[Adapted; needs checking on each GPU]*

- **8.21** A timeline MUST be a 16-byte record: a 64-bit sequence number, a 32-bit status (non-zero means error) and 32 zero bits. This matches the CSF 64-bit sync object. Records MUST be mapped non-cacheable, because on Sky1 a cached read could stay stale forever and look like a stall.
- **8.22** Scene Core MUST evaluate pending acquire points by copying the record out at each latch, reading the sequence number with one 64-bit single-copy load (Q-10), then the status. It needs no wake-up per fence. Latches are driven by the vblank Line, and by a timer when no vblank occurs, as with an output off or under VRR. A status error fails the update as `Discarded(GpuFault)`, and a decreasing sequence number marks the surface stalled.
- **8.23** Where a GPU cannot write the record itself, the GPU service MUST write it on completion.
- **8.24** Client waits on release points MAY use a Signal raised by the GPU service or Scanout. On CSF the prompt is `SYNC_UPDATE`.
- **8.25** Records belonging to different clients MUST NOT share a page, and the receiver's read-only mapping MUST be kernel-enforced. Otherwise a hostile value is not confined to one surface.
- **8.26** Whether a GPU writes the record only after pixels reach memory MUST be established per GPU before it is supported.

### Compressed formats

A client that writes a linear buffer can garble only its own window. With compressed modifiers such as AFBC, the DPU parses client-written headers, so a bad header might hang or error the display for everyone. This is unverified.

- **8.27** Compressed modifiers MUST NOT be allowed for direct scan-out of client-writable pools until the DPU's behaviour on hostile headers is established. The Renderer may still sample them on the GPU, subject to the same check on the GPU's side.

### GPU driver

- **8.28** On Sky1, Vulkan is provided by Mesa's panvk over a Rust GPU service, which presents what `chinese-wall/specs/panthor/10-uapi.md` describes as native IPC. This is decided by the owner. It is the largest C dependency in the stack, and it requires Arm's `mali_csffw.bin`. *Port note (2026-12-03):* **overridden by the owner (V-31).** Mesa and panvk are not used. Vulkan on Sky1 is a first-party, Vulkan-compliant implementation (V-35), with a first-party Mali driver and shader compiler over the same GPU service. `mali_csffw.bin` is still required.

## 9. Outputs, scale and colour

### Outputs

- **9.1** Applications MUST see outputs only as objects with name, physical size, refresh range, scale, colour characterisation and a removal event. Positions in a global layout are not exposed (10.9–10.11).
- **9.2** Output layout and mode changes are made through a capability held by the Shell's settings component.

### Scale

- **9.3** Scale MUST be a rational number with an integer numerator and denominator.
- **9.4** Configuration MUST give size in physical pixels, together with the scale. A client that renders at exactly that size MUST get a 1:1 pixel mapping with no resampling. Logical size is a client-side derived quantity, so Wayland's rounding disputes cannot arise.
- **9.5** A surface spanning outputs of different scale is configured for one output, chosen by the Window Manager. The compositor resamples for the others.

### Colour and HDR

Colour is in the base specification. The prior-art survey did not cover HDR, so nothing here has capability-OS precedent, and this section depends on Wayland's colour work and on future review by colour specialists.

- **9.6** Each update MAY carry a colour description: primaries, transfer function and luminance, or an ICC profile in a memory object. The default is sRGB.
- **9.7** Output colour state MUST live in display configuration and be held by the compositor. No colour daemon exists.
- **9.8** Output characterisation MUST be readable by clients, so applications do not apply corrections twice.
- **9.9** A **ColorMeasurement** capability MUST provide a bit-exact path from a surface to the output with all compositor colour operations disabled. Calibration tools then need neither a separate session nor to turn off colour management by hand.
- **9.10** Loading a calibration profile MUST be a capability-gated display configuration operation. Gamma and LUT adjustment MUST NOT require a full profile. Where hardware falls short, the Renderer MUST apply the correction: Linlon-D6's gamma table uses one curve for all three channels.

### Display hardware

- **9.11** The Scanout driver MUST take qOS's `serve` and `session` shape, with the lease as a stack frame. An output switched off is an ended Lease, and clients see `Offscreen`, not removal.
- **9.12** The first step MUST be to look. A display lit by firmware (`Inherited`, as DPU4 is) MUST be adopted without blanking where the class allows.
- **9.13** Planes are scarce: Linlon-D6 has four read layers per pipeline. The secure plane reserves one when active, and the rest are assigned per 7.14.
- **9.14** Flip-done and underrun MUST reach Scene Core as feedback. Underruns MUST be counted, because they are the measure of display-path failure.

## 10. Windows

### Window Manager contract

- **10.1** Policy MUST live in the Window Manager, a separate sandboxed client. Scene Core offers it atomic **manage sequences**, in which it reads pending window state and commits a complete placement decision. *[Adapted: River, Genode]*
- **10.2** A desktop environment is a Window Manager, Decorator and Shell. Desktops MUST NOT need to reimplement the compositor.
- **10.3** A toplevel MUST follow a configure and acknowledge cycle. Size changes are applied through the content update that acknowledges them.
- **10.4** If the Window Manager fails, windows MUST stay on screen in their last positions, and input keeps working with a built-in minimal fallback policy until restart.

### Decorations

- **10.5** A toplevel MUST state a preference for `System` or `Client` decorations. Every Window Manager MUST support `System`. Refusal is not an option, which ends the GNOME-style split.
- **10.6** `Client`-decorated surfaces MUST declare title-bar, close and resize regions as data in the content update.
- **10.7** Move, resize and close MUST work regardless of client drawing. Scene Core handles declared regions if the client does not respond, and system gestures always work.
- **10.8** The compositor MUST ping each toplevel's event loop. After 5 s *(prov.)* without an answer the window is `Unresponsive`, and the Window Manager MUST offer force-close, which Session Authority carries out through its process capability. *Merge note:* `Child` can't be sent and only a parent can kill, so Session Authority MUST be the parent of every application it may force-close.

### Placement

- **10.9** A client MAY obtain a **Placement Frame**, a coordinate space shared by that client's windows, in physical pixels and with its origin chosen by the Window Manager.
- **10.10** Within a frame, a client MAY request position and stacking among its own windows. Each request MUST return `Placed(actual)` or `Denied(reason)`. Silent failure is forbidden.
- **10.11** Clients MUST NOT learn global coordinates or the position of other clients' windows.
- **10.12** `keep_above` is a request subject to policy. It MUST return a result, and it MUST be implemented by every Window Manager, though policy MAY deny it.
- **10.13** A client MAY map a window without activation. It MAY request and observe a minimized state. Window icons are set as buffers.

### Activation

- **10.14** Activation is a transferable **activation token**, a capability minted from a real input event. An app that launches or hands off to another passes the token along.
- **10.15** A denied activation MUST return a reason and set a demands-attention state. Behaviour on denial is defined here so that it is the same everywhere.

### Embedding

- **10.16** Cross-client embedding MUST use one-shot **view token** pairs: the host keeps the viewport end, the child gets the view end. *[Proven: Flatland]*
- **10.17** Hosts size viewports. Children propose sizes. Input routes through the focus chain, and a host cannot read the child's pixels without capture.
- **10.18** Synchronised resize across clients is opt-in and MUST have a deadline (100 ms *(prov.)*), after which each side proceeds alone. A hostile child cannot stall its host.

### Application menus

- **10.19** A client MAY export a typed menu model object, which the Shell renders. This is the native replacement for D-Bus menus.

## 11. Input

### Delivery

- **11.1** Input services deliver events through the Input Arbiter to Scene Core, which routes them by focus. A client receives input only when it has focus or a capability for it.
- **11.2** Keys MUST be identified by USB HID usage. Evdev codes MUST NOT appear in the protocol.
- **11.3** Keymaps MUST be delivered as a versioned binary table in a read-only memory object, with an interpreter in the client library. The bridge converts them to XKB where required.
- **11.4** Event timestamps MUST be nanoseconds on the system clock (3.9). Serials MUST be 64-bit.
- **11.5** Pointer motion and scroll MUST use State or Accumulate classes. Key, button and touch transitions MUST be Reliable.

### Pointer

- **11.6** Pointer lock, confinement and relative motion MUST be in the base profile.
- **11.7** A focused client MUST be able to warp the pointer within its own surfaces. The request returns a result.
- **11.8** The cursor MUST be drawn by the compositor on its own plane where one exists.

### Hotkeys

- **11.9** A client holding the **Hotkey** capability proposes a trigger and action name. The result MUST be `Accepted(trigger)`, `Rebound(trigger)` or `Denied(reason)`, so the app can show the actual binding.
- **11.10** The user MAY override any binding through the Shell. Press and release MUST both be delivered, and press MUST carry an activation token.

### Injection and capture

- **11.11** One **InputInjector** capability covers all synthetic input: keyboard, relative and absolute pointer, and touch. It is scoped by grant to a target such as one window, one app or the session.
- **11.12** One **InputCapture** capability covers KVM-style redirection of physical input.
- **11.13** Each MUST be persistent by grant (5.6) so that automation survives restart without a new prompt.
- **11.14** Secure-plane input MUST NOT be reachable by injection or capture.

### Keyboard layouts

- **11.15** A **KeyboardLayout** capability MUST permit listing and switching layouts from a script or tool. Per-window layout policy MUST live in the compositor.

## 12. Text input

- **12.1** Text input is a three-party contract among client, Scene Core and IME. Exactly one protocol exists, and every toolkit and IME uses it.
- **12.2** IMEs are ordinary clients with an **InputMethod** capability. Several MAY be installed, and the user selects the active one.
- **12.3** The caret and preedit rectangle MUST be sent in surface-local physical pixels as part of the content update, so geometry matches the frame the user sees.
- **12.4** IME popups MUST be a first-class surface role, positioned by Scene Core relative to the caret and kept on screen, with scale taken from the target surface.
- **12.5** Text input MUST be enabled by default in the client library, and toolkits MUST NOT need an opt-in flag.
- **12.6** Key filtering for IMEs MUST use the same mechanism as accessibility filtering (13.6).

## 13. Accessibility

Accessibility is a base requirement. A system or toolkit that omits it does not conform. The only available design precedent, GNOME's Newton, is a prototype whose last public update found was in 2024, so this section needs review by blind and low-vision users before it is frozen.

- **13.1** Toolkits MUST publish an accessibility tree as incremental deltas carried in the content update, so the tree always matches what is on screen.
- **13.2** Scene Core brokers the tree. Applications never connect directly to assistive technology, and it can be read only with the **AT** capability.
- **13.3** The AT capability MUST be granted to a specific AppIdentity by explicit user consent. It MUST NOT depend on a process claiming a name.
- **13.4** An AT grant MUST be able to combine tree reading, capture and injection. Voice control, OCR and scripted tools get the same path as screen readers.
- **13.5** AT MUST work on the login screen, lock screen and Shell. Session Authority's trusted UI MUST publish a tree too, and AT runs in the greeter with a grant set by the system owner.
- **13.6** Key filtering MUST be declarative. The AT registers the keys and combinations it wants, and Scene Core matches them with no round trip, so ordinary keystrokes gain no latency. *[Novel]*
- **13.7** A modal mode MAY route all keys through the AT. Each decision has a deadline (20 ms *(prov.)*). On expiry the key passes through, and repeated expiry disables the mode with an audible alert.
- **13.8** Magnification, colour filters and high contrast MUST be Renderer features, controlled through a capability.
- **13.9** Conformance MUST include a screen-reader test over reference applications (§18).

## 14. Clipboard and drag-and-drop

- **14.1** A **Clipboard service** MUST own the clipboard and primary selection. Content survives its source application.
- **14.2** Formats up to a size limit (16 MiB per offer *(prov.)*) MUST be copied into the store eagerly. Larger formats stay lazy, source-held and lost when the source exits, and the offer MUST say which is which.
- **14.3** An offer MAY carry a `Sensitive` flag, which excludes it from history and limits its lifetime.
- **14.4** Reading MUST require a token derived from a user gesture, such as a paste key event. *[Adapted: Qubes]*
- **14.5** A **ClipboardHistory** capability MUST be granted to a named client, and it is the only way to monitor changes.
- **14.6** Drag-and-drop MUST use typed offers and transfer data through handles. Dragging a toplevel, as with tab tear-off, MUST be in the base profile.

## 15. Capture and remoting

### Capture

Capture is one routed session type used by everything: screenshots, screen sharing, recording, AT and remote desktop. A display driver and a remote desktop server use the same interface, as in Genode.

- **15.1** There MUST be exactly one capture interface. Conforming systems MUST NOT offer an alternative.
- **15.2** A target MUST be an output, a window, an AppIdentity's windows or a region.
- **15.3** A capture session MUST provide, from version 1: damage, cursor as separate metadata, colour description, timing, and target loss and return events.
- **15.4** Frame delivery MUST use buffers negotiated through the Allocator, with zero-copy where the participants allow it.
- **15.5** Target selection MUST use the powerbox (5.4). Standing capture uses a Grant with a selector (5.7).
- **15.6** Surfaces marked as excluded from capture MUST appear blanked. Secure-plane content MUST NOT be capturable by any means.
- **15.7** Capture MUST survive restart of the capturing service or the compositor, using §16 rules.

### Remote desktop

- **15.8** The base system MUST provide headless outputs and synthetic seats, so a session can exist with no physical display.
- **15.9** Session Authority MUST support remote login, including multi-user sessions and hand-off of a session between local and remote use.
- **15.10** A remote adapter is an ordinary client built from capture, injection, headless output and audio capabilities.
- **15.11** A compressed-buffer transport MUST be defined for network use. Per-application remoting through a schema-less proxy (6.5) is reserved for a later version.

## 16. Resilience

Each failure has a defined level, and each level has a defined effect on clients.

| Level | Failure | What clients see |
|---|---|---|
| 1 | Renderer crash | Delayed feedback only |
| 2 | Window Manager or Decorator crash | Nothing; policy pauses briefly |
| 3 | Scene Core crash or live upgrade | Automatic reconnect, windows restored |
| 4 | GPU reset | Per-context loss with resubmission |
| 4a | Scanout service crash | Brief blank; clients keep running (16.14) |
| 4b | GPU service crash | All contexts lost; display keeps last frames (16.15) |
| 5 | Session Authority crash | Session ends; next login restores from saved state |

### Renderer

- **16.1** Session Authority MUST restart a failed Renderer, and Scene Core MUST rebuild its frame plan. Client sessions MUST be unaffected. Target: restored picture within 500 ms *(prov.)*. *Merge note:* a hung Renderer needs killing first, so Session Authority MUST be its parent, which a boot-manifest domain doesn't yet say how to be (Q-25).

### Window Manager

- **16.2** A restarted Window Manager MUST receive every existing window in an adopt sequence. *[Proven: Arcan]*

### Scene Core

- **16.3** Each client MUST hold a **rendezvous capability** issued by Session Authority, independent of any Scene Core instance.
- **16.4** Scene Core MUST journal window identity, geometry, focus and stacking to a memory object held by Session Authority.
- **16.5** On losing Scene Core (3.5) the client library MUST reconnect through rendezvous and replay its surface tree from a shadow copy. Buffers remain client-owned.
- **16.6** Recovery MUST be implemented once in the client library and MUST be active for every client. Toolkits do not opt in, which is the only way to avoid Wayland's "only Qt6 survives" outcome.
- **16.7** Live upgrade MUST use the same path with a planned handoff.

### Window identity and session restore

- **16.8** Each toplevel MUST have a stable **WindowIdentity**, scoped to its AppIdentity. One mechanism serves crash recovery, session restore and live upgrade.
- **16.9** Window state MUST be saved continuously and crash-safely, not only when a window closes.

### GPU reset

- **16.10** Reset MUST escalate through the steps each class offers. On CSF that is group termination, then soft reset with firmware reload, then a reset through the supply server. No per-engine step exists there. *[Adapted: Windows TDR]*
- **16.11** A client whose context is lost MUST get a typed `ContextLost` event, and innocent clients MUST get `ContentLost` only if their buffers actually were. CSF tracks this as a group's *innocent* flag.
- **16.12** A client that repeatedly causes resets MUST lose its GPU capability until the user restores it.
- **16.14** Scanout death counts as its lease release, so the block quiesces. On restart it re-acquires and looks (9.12). Scene Core re-sends the current frame. Where the display Master is unconfined, Loans stay out until a reset is reported.
- **16.15** On Sky1 the GPU is unconfined, so GPU service death leaves the Master `Loose`: its Loans stay out until the supply server reports a reset. The service then restarts, reloads firmware and reports `ContextLost` to every client. Scanout keeps showing what it has.
- **16.16** The GPU's MCU is a foreign peer, and a soft reset may be enough to stop it; `Pinned` is evidenced only for the Q8B's DSP. If a GPU lease does end `Pinned`, the GPU stays powered and unusable, and its pools do not return before reboot. The system SHOULD then continue on a software Renderer and tell the user.
- **16.17** A GPU lease ending for power management MUST suspend groups, not lose them. Clients see only delay.

### All other services

- **16.13** Every service interface MUST declare its reset behaviour. Arcan's 2026 finding is that recovery fails across any sideband service that lacks this: Xwayland tolerated a reset and PipeWire did not.

## 17. Compatibility

Wayland clients will be needed for many years, and the record in this field shows that ecosystem starvation kills good designs. The bridge is a permanent, funded part of the system.

- **17.1** A Wayland bridge MUST run per client and be sandboxed with that client's capabilities only.
- **17.2** The bridge MUST translate to the native protocol and synthesise fd, dma-buf and syncobj semantics from native handles. This is non-trivial and MUST be scheduled early.
- **17.3** Bridge scope MUST be stated per protocol, and MUST cover at least the core, xdg-shell, buffer sharing, explicit sync, fractional scale, colour management, text input and clipboard.
- **17.4** X11 is supported only through Xwayland on the bridge. The scale policy for X11 clients MUST be stated, with a choice of sharp at native resolution or scaled.
- **17.5** Wine-class layers SHOULD get a direct native backend early, without going through the bridge.
- **17.6** Rust toolkits are reached through small backends: a `raw-window-handle` variant, then `winit`, `wgpu` and `ash` support. *Port note:* these serve ported applications. `winit` resolves to 73 crates and `wgpu` to 62 on a Linux target ([10](10-dependency-policy.md)), so no first-party component may depend on them.
- **17.7** The system MUST NOT provide a terminal emulator, a pseudo-terminal or any VT escape interpretation, natively or in the bridge. Text programs run in text windows ([08](08-command-environment.md)).
- **17.8** A bridged X11 or Wayland client that needs a pty, such as `xterm`, is unsupported. The bridge MUST report that failure and MUST NOT emulate one.

## 18. Profiles, conformance and governance

Wayland's record suggests that non-implementation and reviewer attention did more harm than any wire-format flaw. A better protocol alone will not fix that.

- **18.1** A versioned **Desktop Profile** MUST list every mandatory interface. Everything in this specification is mandatory in Profile 1 unless marked otherwise.
- **18.2** A system claims conformance only by passing the public conformance suite. A Window Manager or Shell has its own conformance tests, so desktops cannot silently drop features.
- **18.3** There is one reference compositor core. Desktops differ in policy (10.1–10.2), not in protocol support.
- **18.4** Stability labels MUST track deployment:
  - **Experimental:** no compatibility promise. It sunsets automatically 12 months *(prov.)* after introduction unless promoted.
  - **Candidate:** implemented, with conformance tests and at least one shipping application.
  - **Stable:** in a Desktop Profile. Compatibility is guaranteed.
- **18.5** Proposals MUST receive a decision within a bounded time (90 days *(prov.)*). Silence is not a veto.
- **18.6** Application, toolkit and engine developers MUST hold review seats.
- **18.7** Colour, text input and accessibility MUST each have a named owner and a named backup.

## 19. Implementation rules

These adopt qOS's rules, so that CDS services are ordinary qOS servers.

- **19.1** Core protocol crates MUST be `no_std`, build on the `qos` crate, and not depend on `libc`, on POSIX or on a particular async runtime. They MUST build for aarch64 and riscv64 from one source.
- **19.2** CDS services MUST be `forbid(unsafe_code)`. The only exceptions are the Renderer and the GPU service's driver boundary (Mesa's, until V-31), whose `unsafe` MUST be confined to named modules with stated invariants. Macros supplying `unsafe` are trusted code and audited as such.
- **19.3** Scene Core's present path MUST NOT allocate after startup.
- **19.4** A panic in a service MUST lead to the failure handling in §16, never to undefined state.
- **19.5** Smithay and cosmic-comp MAY be mined for renderer and input logic. Their Wayland frontends are not used, and `rustix` and fd-based event loops will not port to qOS.
- **19.6** No safety property MAY rest on `Drop`. Every "must eventually happen" needs a record elsewhere, in the kernel or a service.
- **19.7** No code MAY hold a `&T` into memory another agent can write. Ring and timeline data is copied out, then validated once.
- **19.8** Drivers MUST follow qOS's rule that borrows are for what touches silicon and `Result` is for what goes through the kernel.
- **19.9** A chip difference MUST be a class or a parameter, never a runtime board test (rule 10).
- **19.10** Every dependency MUST satisfy [10](10-dependency-policy.md). 19.5 is read under it: mined code is reimplemented or vendored, never taken as a crate tree.

## 20. Acceptance criteria

The system is not done when it runs, only when these pass. All thresholds are *(prov.)*.

| ID | Criterion | Target |
|---|---|---|
| AC-1 | Input-to-photon latency, photodiode-measured | No worse than a tuned Linux Wayland compositor on identical hardware, across windowed and direct scanout |
| AC-2 | Added latency of Scene Core and Renderer hop | Under 1 ms at p99 |
| AC-3 | Slow client | A client that stops reading for 60 s causes no memory growth beyond its quota and no effect on others |
| AC-4 | Hostile fence | A never-signalled point causes no missed frames on other surfaces |
| AC-5 | Renderer kill during load | No client sees an error; picture back within 500 ms |
| AC-6 | Scene Core kill | Every conforming client reconnects, with window geometry intact |
| AC-7 | Window Manager kill | No window lost; input keeps working |
| AC-8 | GPU reset by one client | Other clients continue |
| AC-9 | Screen reader | Reference apps, login screen and Shell are usable with no sighted help |
| AC-10 | Capture grant for a future window | Works after reboot with no new prompt |
| AC-11 | Authority audit | A client spawned with no grants can reach nothing except its own session |
| AC-12 | Frame-path kernel cost | No `lend`, `retire`, `map`, `unmap` or `call` per frame; syscalls per frame counted and budgeted against qOS's single lock |
| AC-13 | Boot handover on Sky1 | Firmware's lit display is adopted with no blank |
| AC-14 | GPU service kill | Display keeps showing; clients get `ContextLost` and recover |
| AC-15 | Frame Pool safety | Lease checker passes with `lent` as a set, two Streams, a mixed `Loose` and drained pool, and a member leaving while others stay. *Passes, reproduced at the merge, on one Memory only. Per-Master rights and the frame protocol aren't modelled ([02](02-kernel-contract.md))* |
| AC-16 | Timeline hostility | Hostile writes to one client's records affect no other surface, and no torn read trips 8.22 |

## 21. Open decisions

| ID | Decision | Recommendation | Owner or dependency |
|---|---|---|---|
| D-1 | ~~Which kernel?~~ | Closed: qOS | |
| D-2 | ~~Frame Pool shape~~ | Closed: many Loans on one Memory. AC-15 passes, within its limits | |
| D-3 | ~~GPU driver strategy~~ | Closed again, 2026-12-03: first-party, from scratch (V-31). Was Mesa panvk (8.28) | |
| D-4 | Scene Core and Renderer split (4.2, 4.3) | Build it and measure AC-2; merge only if it fails | Prototype |
| D-5 | Client-signalled timelines (8.7) | Allow, with 8.8 to 8.10 | AC-4 result |
| D-6 | Session per client versus per surface group (6.1) | Per client, with more where threads need them | Transport measurements |
| D-7 | ~~Kernel messages or shared rings?~~ | Closed: Rings (6.1) | |
| D-8 | Eager clipboard limit (14.2) | 16 MiB, then measure | Usage |
| D-9 | Protected (DRM) content | Out of scope for Profile 1 | Not researched |
| D-10 | Audio in remote sessions and capture (15.10) | Needs its own specification | Audio design |
| D-11 | ~~K3 as a target~~ | Closed: supported, with drivers stated as unisolated | |
| D-12 | Does Adreno (Q8B) suit memory timelines? | Check `chinese-wall/specs/adreno-a690`; 8.23 is the fallback | Before Q8B work |
| D-13 | How does the DPU treat a hostile compressed header? | Read the Linlon spec, then test on the board; 8.27 holds until then | Before enabling compressed scan-out |
| D-14 | Should a Scanout crash avoid blanking? | No: 16.14 accepts a brief blank. It would need holder adoption, a larger kernel ask | Revisit after AC-5 |
| D-15 | ~~Does Ring still belong among qOS's twelve objects?~~ | Closed: no. It is a library over Memory and Signal, and WaitSet took its place (`kernel/04`) | |

## 22. Bring-up order

The field's largest failures came from deferring the GPU, so this order reaches real Vulkan early. It follows qOS's own plan, which is `machc`, then `qk-core` booted under QEMU.

1. Resolve Q-1 to Q-7 and Q-9 to Q-11 with the kernel design, and run the Frame Pool through the lease checker (AC-15).
2. On a host, build the wire protocol, schema macro, client library and Scene Core against a fake kernel, as `sim_hw.rs` does.
3. When qOS boots under QEMU, bring up sessions and Vulkan on the first-party CPU rasteriser (lavapipe's place, V-31), including WSI and memory timelines.
4. Move to virtio-gpu in QEMU, with Renderer and Scanout as separate domains.
5. Add Session Authority, grants and the Window Manager split.
6. Run the resilience tests AC-3 to AC-8 now, while the design can still change.
7. Bring up the Sky1: Linlon-D6 Scanout first with a CPU-drawn frame, then the G720 and Frame Pools. Test whether the board tolerates the Master abort paths.
8. Build the Wayland bridge in parallel from step 4.
9. Add accessibility with a real toolkit and users, then text input, clipboard, capture and remote.

## Appendix A: Complaint register and traceability

This table registers all 81 entries from the research. Full evidence, root causes and confidence grades are in the [report](research/wayland/report.md); this table says how each one is answered.

The verdict is **V** valid, **P** partly valid, **O** outdated or **I** invalid. A dagger (†) marks an outdated entry whose Wayland fix relies on D-Bus, portals, PipeWire or Linux DRM. Those fixes are unavailable here, so CDS must solve the problem itself.

Status data ages quickly. Re-verify any Medium or Low confidence row in the report before a requirement comes to depend on it.

### Protocol and library

| ID | Complaint | V | Answered by |
|---|---|---|---|
| PRO-01 | No flow control | V | 6.13–6.17, 5.11 |
| PRO-02 | Every error kills the connection | V | 6.8–6.9 |
| PRO-03 | Global removal races | V | 5.1, 6.18 |
| PRO-04 | No request/reply primitive | V | 6.10 |
| PRO-05 | Registry is ambient authority | V | 5.1–5.3 |
| PRO-06 | Versioning dead ends, missing destructors | V | 6.19–6.20 |
| PRO-07 | fd side channel blocks generic proxies | V | 6.5, 6.24–6.26 |
| PRO-08 | No 64-bit type; 4096-byte cap | P | 6.6–6.7 |
| PRO-09 | Destruction is structurally racy | V | 6.3, 6.11–6.12 |
| PRO-10 | XML gives signatures, not semantics | P | 6.21 |
| PRO-11 | Stacks stay tied to libwayland | P | 6.7, 6.23, 8.12 |
| LIB-01 | Threading and queues are subtle | P | 6.2 |
| LIB-02 | C ABI hides errors and aborts | V | 6.16, 6.23 |
| LIB-03 | wayland-server unfit for privileged use | P | 19.1–19.4 |

### Graphics and output

| ID | Complaint | V | Answered by |
|---|---|---|---|
| GFX-01 | Implicit sync breaks Vulkan and NVIDIA | O† | 8.6–8.11 |
| GFX-02 | Explicit sync is Linux-bound, four paths | V | 8.6, 8.13, 8.21–8.24 |
| GFX-03 | Pacing, FIFO stalls, occluded windows | P | 7.8, 7.10 |
| GFX-04 | Latch deadline not visible | V | 7.9 |
| GFX-05 | Buffer path is Linux DRM | V | 8.1–8.4, 8.16–8.20, 8.27 |
| OUT-01 | Fractional scaling blurry or missing | O | 9.3–9.5 |
| OUT-02 | Xwayland blurry on mixed DPI | P | 17.4 |
| OUT-03 | No HDR or colour management | O† | 9.6–9.8 |
| OUT-04 | HDR coverage uneven | P | 9.6–9.8, 18.1 |
| OUT-05 | ICC calibration weak | V | 9.9–9.10 |
| OUT-06 | No VRR on GNOME | O† | 7.12 |
| OUT-07 | No tearing on GNOME | V | 7.12 |
| OUT-08 | Inherent input lag | O | AC-1, AC-2 |
| OUT-09 | Xwayland adds game latency | P | 17.5 |

### Capture and remoting

| ID | Complaint | V | Answered by |
|---|---|---|---|
| CAP-01 | Screen sharing does not work | O† | 15.1–15.5 |
| CAP-02 | No single capture API | V | 15.1, 18.1 |
| CAP-03 | Repeated prompts, fragile tokens | P | 5.4, 5.6–5.8, 15.5 |
| CAP-04 | Capture stack heavy, colour retrofitted | V | 15.3–15.4 |
| CAP-05 | No network transparency | P | 6.5, 15.11 |
| CAP-06 | No headless or multi-user remote | V | 15.8–15.10 |

### Windows

| ID | Complaint | V | Answered by |
|---|---|---|---|
| WIN-01 | Apps cannot place toplevels | V | 10.9–10.11 |
| WIN-02 | No always-on-top request | V | 10.12 |
| WIN-03 | Window icons | P | 10.13 |
| WIN-04 | Cannot raise or focus self | P | 10.14–10.15 |
| WIN-05 | Cannot map without activation | V | 10.13 |
| WIN-06 | No minimized state or global position | V | 10.13; global position refused by 10.11 |
| WIN-07 | GNOME refuses server-side decorations | V | 10.5 |
| WIN-08 | Decorations differ per toolkit | V | 10.5–10.6 |
| WIN-09 | Hung CSD app cannot be moved or closed | P | 10.6–10.8 |
| WIN-10 | No cross-client embedding | V | 10.16–10.18 |
| WIN-11 | No global menu path | V | 10.19 |

### Input and text

| ID | Complaint | V | Answered by |
|---|---|---|---|
| INP-01 | No global hotkeys | O† | 11.9–11.10 |
| INP-02 | Cannot choose or read trigger | V | 11.9 |
| INP-03 | No universal xdotool replacement | P | 11.11, 11.13 |
| INP-04 | KVM-style capture missing | P | 11.12 |
| INP-05 | No layout control | V | 11.15 |
| INP-06 | Pointer warp impossible | P | 11.7 |
| INP-07 | No mouse capture for games | O | 11.6 |
| INP-08 | Absolute injection unsupported | I | 11.11 |
| IME-01 | IME stack fragmented | V | 12.1–12.2, 12.6 |
| IME-02 | CJK popups misplaced | V | 12.3–12.4 |
| IME-03 | Chromium IME off by default | P | 12.5 |

### Accessibility

| ID | Complaint | V | Answered by |
|---|---|---|---|
| A11-01 | Screen readers do not work | P | 13.1–13.2, 13.5, 13.9 |
| A11-02 | No portable accessibility API | V | 13.1–13.7 |
| A11-03 | Voice, OCR, scripted AT have no path | V | 13.4 |
| A11-04 | Newton has not delivered | V | 13 (base requirement), 18.7 |
| A11-05 | Key monitor trust rests on a bus name | V | 13.3, 5.2 |

### Clipboard

| ID | Complaint | V | Answered by |
|---|---|---|---|
| CLP-01 | Clipboard lost when app closes | P | 14.1–14.2 |
| CLP-02 | Clipboard managers fail | P | 14.5 |
| CLP-03 | Primary selection fragile | P | 14.1 |
| CLP-04 | Drag-and-drop problems | P | 14.6 |

### Resilience

| ID | Complaint | V | Answered by |
|---|---|---|---|
| RES-01 | Compositor crash kills the session | V | 16.1–16.7, 16.14–16.17, 4.3 |
| RES-02 | No session restore | P | 16.8–16.9 |

### Ecosystem and governance

| ID | Complaint | V | Answered by |
|---|---|---|---|
| ECO-01 | Per-compositor variance | V | 18.1–18.3 |
| ECO-02 | Every desktop reimplements the server | V | 10.1–10.2 |
| ECO-03 | Slow process, single-NACK veto | P | 18.5 |
| ECO-04 | Big compositors hold a veto | V | 18.1–18.3 |
| ECO-05 | App developers lack a vote | V | 18.6 |
| ECO-06 | X11 removed before parity | P | 17.1–17.4 |
| ECO-07 | "Wayland breaks everything" | P | 17.3, 18.1 |
| ECO-08 | Xwayland is not a full escape hatch | P | 17.4 |
| ECO-09 | Wayland requires systemd | I | No action; 1.3 excludes it anyway |
| ECO-10 | GNOME requires systemd | V | 1.3, 4.1 |
| ECO-11 | Desktop features need D-Bus and portals | V | 1.3, 5.1–5.9 |
| ECO-12 | Non-Linux is second-class | V | 1.3, 8.3–8.4, 8.12–8.14 |
| ECO-13 | Stability labels carry no information | V | 18.4 |
| ECO-14 | Critical work depends on a few people | V | 18.7 |
