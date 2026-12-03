# 04. The design in Rust

> **Historical record (superseded by V-27, 2026-12-03):** The active kernel and runtime are now implemented in modern C23 (see [03](03-language.md) and [14](../14-decisions.md)). The object model, Lease/Window revocation protocol, budgets, WaitSet, and Link rules designed and checked here still govern the C23 implementation.

Status: draft 2. This turns the model (02) into a Rust design and attacks
the parts that could be attacked without hardware. Nothing here has run on a
Sky1 or in a real kernel. Draft 0 was written for Sky1 alone, and 05 tested it
against two other boards and broke parts of it. The text below is corrected.
The machine crates it describes are now generated (06).

Each claim is one of three kinds:

- **Measured:** something in `experiments/` reproduces it.
- **Decided:** a choice, argued here, not tested.
- **Open:** see the end.

## What the pass found

`experiments/enforce` proved the language could express the model. It used a
toy: fixed physical addresses, nothing revoked, grants from nowhere. Replacing
the toy changed the design more than expected.

| Finding | Consequence | Evidence |
|---|---|---|
| A stalled provider blocked a lease forever, with every holder behaving | Deadlines cover providers as well as holders | `lease`, first run |
| The `Loan` drop trick rejects correct code, such as draining a table and retiring each entry | Trick dropped. No safety property may rest on `Drop` | `enforce/rust/holes.sh` |
| So `mem::forget` is only a leak | The ban in 03 is withdrawn | `FreeWhileLent`, `attacks.sh` |
| A lease and a view of it can't sit in one struct | A lease is a stack frame. This shapes every driver | S14 |
| `Lease::stream` tied to the lease's lifetime could never be sent anywhere | Borrows only for what touches silicon | `Handover` wouldn't type-check |
| The probe let you write to a `Buffer<Clean>`, so E09 had a hole | Memory operations exist only on the states that allow them | `holes.sh`, S01 |
| A `wire!` struct with padding sends the sender's stack across the boundary | Padding is a compile error | S18 |
| `forbid(unsafe_code)` doesn't flag `unsafe` from another crate's macro | Such macros are trusted code, and audited as that | `attacks.sh` |
| `asm!` with a computed address cost 13 instructions against C's 8 | The offset is an `asm!` immediate, now 7 | `attacks.sh` |
| A failed bring-up could report `Gpu<Off>` with the domain on | Typestate values have no public constructor, and a failure reports where it stopped | `srv_power.rs` |
| A check on the lease in `lend` did nothing | Removed. `Dep::Live` is the real guard | Same state count with and without it |
| The GPU's five steps span SMC, a mailbox and AML | The sequence moves to the supply server. **The AML interpreter is in the supply path** | `machine/sky1.mach`, board notes |

The method matters as much as the list. Several of these turned up only
because a clean result was treated as suspect (see "The protocol").

## Two rules

These came out of the pass, and most of the API follows from them.

**1. Borrows are for what touches silicon. `Result` is for what goes through
the kernel.** A register access is a bare load: nothing can answer "revoked",
so the compiler has to prove it's safe, and it borrows the lease. A `Stream`
call is a syscall, which can answer, so a `Stream` borrows nothing and can be
stored or sent. Only `Reg` and the views that produce it have a lifetime.

**2. No safety property rests on `Drop`.** Safe Rust can always skip a
destructor, so `Drop` is a convenience. Every "must eventually happen" has a
kernel record behind it: a lost `Loan` stays lent, and a lost `Lease` stays
held, until the domain dies or a deadline passes. Skipping a destructor
costs the domain its own resources and costs nobody else anything.

## Trust layout

| Crate | What | `unsafe` | Runs |
|---|---|---|---|
| `qk-arch` | Vectors, MMU, interrupts, translators; one per ISA | yes, audited | EL1 or S-mode |
| `qk-core` | Object graph, capabilities, leases, scheduler logic | **none** | EL1, and on the host under the checker |
| `qos` | Syscalls, `Reg`, `Lease`, `Buffer`, `Loan`, `Ring`, `Wire` | yes, audited | every domain |
| `classes`, `sky1`, `q8b`, `k3` | Generated: classes, instances, lifecycles, grants | generated, audited through the generator | every domain |
| `machc` | Host tool: descriptions to those crates, checks, reports and the kernel manifest | n/a | build |
| drivers, servers | Everything else | **`forbid`** | EL0 |

**Decided.** The change from earlier thinking is `qk-core`. The kernel's
policy is a pure state machine behind a `Hal` trait, so the code the checker
explores is the code that ships. `experiments/lease` is that crate's first
module: `no_std`, no allocation, `forbid(unsafe_code)`, indices instead of
pointers. Moving it into a kernel means giving it a real `Hal` and larger
tables, and the same check keeps running against it.

**Measured.** `shape/attacks.sh` tries 46 ways round this from a `forbid`
crate. 40 are blocked. 6 compile and are argued harmless in the script, which
fails if one stops compiling, or if a `block` gets through.

That list once passed with a hole the compiler can't see: safe functions in
`qos` that took an index and did no bounds check. So `shape/audit.py` lists
every safe function that takes a number and reaches memory, and fails until
each is recorded with what bounds it. It catches a function with the check
missing, and only a person can say the recorded check is right.

## A driver's shape

**A lease is a stack frame.** The natural driver struct is impossible (S14):

    struct Driver<'a> { lease: Lease<Dpu4>, regs: Regs<'a, Dpu4> }   // self-referential

Rather than fight that with `unsafe`, the design makes it the structure:

    fn serve(port, ring, persist) {
        loop {
            let lease = Lease::acquire(port)?;       // blocks until supplied
            session(&lease, ring, persist)?;         // returns on Quiesce
            lease.release();                         // by value: no view can be alive
        }
    }
    fn session(lease, ring, persist) {
        let regs = lease.window();
        let dpu = match Dpu::inherit(&regs).look() { .. };   // rule 11
        loop {
            match lease.wait() {
                Event::Line => { .. }
                Event::Quiesce => { dpu.stop(); return Ok(()) }
            }
        }
    }

Three properties follow, and all are measured (`drv_dpu.rs`, S02, S03, S04):

- A cooperative driver can't hold a view past release. `release` takes the
  lease by value, so the borrow checker requires every view to be gone.
- What survives a power cycle is `Persist`, which can't hold a view.
- Quiesce isn't an asynchronous interruption. It's a value returned from
  `wait`, at a point the driver chose.

That resolves the tension the probe hid: the compiler reasons about scopes,
and a revocation arrives from outside. **The language covers the cooperative
case and the kernel covers the rest.** A driver that misses its deadline
takes a page fault, which is rule 5 doing its job.

Typestate lives in locals inside `session`, never in struct fields, which
avoids the usual `Option::take` dance. `sim_main.rs` runs this through two
power cycles on a fake kernel: the first inherits a lit engine, the second
restarts a stopped one, and nothing touches the block after `release`.

Drivers are generic over their instance
(`I: Instance<Class = LinlonD6>`), so one source serves all five DPUs and
each image gets a copy for the instances it holds.

User-space drivers have no interrupt context, so E13 goes away outside the
kernel. A Line is an event like any other.

## Registers

**Decided: the generator places every static window at a fixed address in
each domain's address space.** That keeps rule 2's zero-cost form, with
`Fixed<VA>` as a zero-sized base. Discovered devices use `Found<'id>`, a
run-time address plus a brand, and the same `Reg` code serves both (S15).

**Measured:** a three-register path compiles to 7 instructions and `ret` on
aarch64, against 8 and `ret` for raw C at the same address, and matches C on
riscv64 at 7 and `ret` (`attacks.sh`).

Rules for `qos`:

- `Reg` holds an address and **never a reference**. A `&T` into device memory
  lets the compiler add loads of its own, on memory where a stray load can
  hang the bus, and which the kernel may unmap at a deadline.
- Access uses `asm!` rather than `read_volatile`, so the instruction is
  exactly the one written, with the offset as an immediate.
- A view is `!Send` and `!Sync` (S13). Threads that share a block go through
  a type written for it, which doesn't exist yet.
- `Decode` and `Encode` are separate. Whatever a register returns must accept
  every bit pattern, since a device can return any of them, so hardware
  values are never Rust enums directly. What may be written can be much
  narrower: on the Q8B, a type with constants and no constructor (B06, B07).
- A doorbell is its own access kind, and needs a `Published` proof (S07).

## Supply

### Who sequences

**Decided: the supply server owns bring-up order.** The GPU's five steps go
through SCMI over SMC, SCMI over mailbox 6, AML's `_ON`, the reset controller
and the RCSU. In 02 that was the driver's typestate. It moves, for three
reasons: the steps need authority a GPU driver shouldn't have, the RCSU is a
sub-page hazard best held by one owner, and the order becomes data in the
description. A driver sees only a lease, and has no order to get wrong.

Each step is fallible, and a failure hands back the value and the state it
really reached (`srv_power.rs`, S16, S17). `Gpu<S>` has no public
constructor, so a state can only be reached, not asserted.

Costs, stated plainly:

- **The supply server can kill anything below it**, and can break any
  ordering by cutting early. The kernel can't stop a physical cut. It is in
  the trusted base for availability and for the no-SError guarantee.
- **So is the AML interpreter**, because `_ON` is AML on this board. That is
  a lot of foreign bytecode in a trusted path. It could be replaced later by
  observed sequences in the description (rule 10), one power resource at a
  time.
- Mailbox 6's page also holds the CPU performance registers, so DVFS shares
  an owner with SCMI clocks, whether or not that's wanted.

### What a Lease is for

**Decided, unmeasured:** a Lease covers a supply whose loss makes an access
fatal, and its rate is the rate of runtime power management. Two things are
excluded, which answers 02's question about clock gating:

- Hardware's own gating, such as Q-channels, is invisible and safe by
  design, so it isn't a Lease.
- Core idle isn't a Lease, because 360–500 µs exits leave no room for one.
  Incident 10 becomes a static table from the generator: which idle states
  are allowed with which timers in use.

### The protocol

    Held ─end─▶ Quiescing ─release─▶ Severing ─▶ Clear ─done─▶ Ended
                    └───── deadline ────┘  │  ▲     └─ deadline ─┘
                                 deadline, ▼  │ peer acks
                                 peer running: Pinned

- `end` moves the lease and everything below it to `Quiescing`, and each
  holder hears about it through `wait`.
- `release` or a deadline moves it to `Severing`. The kernel unmaps Windows,
  waits for TLBs, aborts Streams, waits for them to drain, and takes back
  every Loan.
- It becomes `Clear` when its dependents are gone **and** its children have
  `Ended`, and only then may the provider cut.
- **An unconfined Master can't be aborted**, so it goes `Loose`: it doesn't
  hold up `Clear`, because only the cut can stop it, and its Loans stay out
  until the provider reports a reset. Memory never comes back early, and may
  never come back at all, which is a safe leak.
- **A foreign peer can't be forced.** At the deadline the lease goes
  `Pinned`, and so does each parent, meaning the provider must not cut. A
  deadline normally ends the argument; here it ends in "leave it on". The
  kernel hears nothing of DSPs: a peer is a dependent only the supply server
  can register, since anyone else could use it to refuse a power-off.
- Nothing can be derived from a lease that isn't `Held`.
- A domain's death counts as its `release`, for what it holds. As a provider,
  its leases carry on with no provider, and the supply simply stays on.

A Window depends on several supplies, and that is a DAG, unlike seL4's tree.
**Decided:** a Window or Stream hangs off exactly one lease, and a *bundle*
(a lease with no provider and several parents) joins supplies. In-degree then
lives in one place, with a static limit from the generator.

**Measured.** `experiments/lease` runs the real code through every reachable
state of a Sky1-shaped machine: three supplies in a clock-under-power chain,
an SMMU with its own power domain, a fate group of two domains, two cores, a
Stream with Loans, spare slots for hostile mints, and a re-grant after a cut.
Holders never have to cooperate, cores keep stale translations until the
hardware clears them, streams go on mastering until drained, and deadlines
fire in any order.

    sky1   holds   15743568 states   worst teardown 16 units
    57 of 57 actions fired

The other chips' scenarios are in 05.

Properties, all checked in every state:

1. No CPU access to a block with its supply off.
2. No CPU use of a window once its lease is clear, even with power back on.
3. No Master running with no supply, or through an unpowered SMMU.
4. No Master reaching freed memory.
5. The kernel never touches an unpowered SMMU.
6. No holder is forced without first being asked.
7. Every ending lease reaches an answer with **no cooperation from anyone**:
   it ends, or it is `Pinned`.
8. A dead domain's Masters stop and its memory comes back, unless an unconfined
   Master still holds it, which is a safe leak.

As with the probe, a pass means nothing without a failing control. Each
safeguard was removed in turn, and all are caught: these 12, and those for
other chips and frame pools in 05:

| Removed | Caught as |
|---|---|
| `NoTlbWait` | stale translation used after `Clear` |
| `NoDrainWait` | Master translated by an unpowered SMMU |
| `MintWhileEnding` | holder forced without being asked |
| `NoCascade` | holder forced without being asked |
| `ClearBeforeChildren` | Master running with no supply (incident 13's shape) |
| `FreeWhileLent` | Master reached freed memory |
| `DeathKeepsDependents` | dead domain's dependent outlived it |
| `ReleaseTrustsHolder` | window used after `Clear` |
| `NoDeadline` | lease stuck with nobody cooperating |
| `LendToDeadStream` | memory never came back |
| `ProviderBlocks` | lease stuck with nobody cooperating |
| `StreamIgnoresSmmu` | Master translated by an unpowered SMMU; with DMA withheld, the kernel touching one |

Three things went differently from the plan, which is the case for doing
this at all:

- **The first run failed**, in one step: `End(0)` stuck, since a child
  lease's provider could wait forever. 02 gave holders a deadline and not
  providers. Forcing that step is safe, because a clear lease has no
  dependents: the worst outcome is a child supply left on under a dead parent.
- **`NoCascade` and `DeathKeepsDependents` passed at first**, and both were
  safe. They broke promises nobody had written as properties, so properties 6
  and 8 were added. That is the point of seeded flaws: they test the
  properties too.
- **A safeguard turned out not to exist.** `LendWhileEnding` left the state
  count exactly the same, so the check was doing nothing. It's gone.

**What this does not cover.** Time: a deadline is "any time after", so the
budget question in 02 is untouched. Whether the bus survives an abort
mid-burst. Lease slot reuse (ABA). A provider restarting and adopting its
leases. And the assumption everything rests on: **a supply is cut
only when its leases are clear.** The PM processor can cut on its own, on a
thermal trip for example, and then the result is still an SError. Rule 5
narrows that failure to firmware's own decisions, and doesn't remove it.

**The kernel holds leases too.** The display SMMU has a power domain
(incident 13) and its provider is in user space, so the kernel depends on a
server for a register block it must touch. A Stream's bundle therefore
includes the SMMU's lease, held by the kernel, and aborts run before that
lease clears. Taking that edge out is caught (`StreamIgnoresSmmu`).

**The generator must prove the graph has no provider cycle.** The supply
server's own Windows hang from leases too. On the Q8B they aren't all roots:
a clock controller can sit in the rail it helps to manage, and reading it with
that rail off resets the SoC. What has to hold is that every chain ends at a
root that never ends. If the mailbox a server uses could be powered off by
what it serves, it could never turn anything back on.

## Memory

| State | CPU may | A Master may |
|---|---|---|
| `Buffer<Cached>` | read, write | only if `Visible` to it, as NVMe is |
| `Buffer<Clean>` | nothing until lent | read, if `Visible` |
| `Loan<I>` | nothing: no accessors | read, write |
| `Buffer<Stale>` | nothing until invalidated | no |
| `SharedBuf<I>` | copies only | read, write, if it `Snoops` |
| `Memory<R, C>` | by `C`: none, or non-cacheable | whichever have `Attached` to it |

`Visible<I>` is generated from `snoops:` in the description, and the
description records what was observed, not `_CCA` (S09, S08, S01). It is keyed
on the **instance**: coherence belongs to the path, so one class can differ
between chips.

**`retire` depends on who is translating.** On a `Confined` Master the kernel
unmaps first, so a device that wasn't done takes an SMMU fault, and no proof
is needed. An unconfined Master has no such wall, so `retire` doesn't exist
for it: `try_retire` takes a closure that must produce a `Quiet`, which only
the class's generated lifecycle can make from what the hardware reports (B01).
The proof is for that Loan and no other: the closure is higher-ranked over the
Loan's borrow and `Quiet` is invariant in it, so the compiler rejects a proof
about anything else (B13). The kernel can't check it. It is rule 9 in a type:
the driver is trusted for this.

Two more ways for memory to move, both needed on the Q8B and neither on the
Sky1 notes' path. `Loan::pass` hands a finished buffer from one Master to the
next, GPU to display, with no CPU in the middle (B10, B11). `SharedBuf` maps
memory for both sides at once, for a snooping Master whose runtime expects
that (B03), and it only offers copies.

**Frame pools.** A swapchain's frames are reached by a GPU, displays and
capture at once, and `retire` per frame would cost an SMMU unmap and sync each
time. So `Memory<R, C>` is a capability several domains hold, counted by the
kernel, and a Master joins with `Stream::attach`, once per Stream and off the
frame path. That gives many Loans on one Memory, each typed by one instance,
and a read-only attachment is enforced by the translator on a confined Master
(B15 to B19). Rights only fall: `attenuate` gives a `Memory<ReadOnly, C>`.

Ownership of a frame is a user protocol's. What the kernel promises is that the
pages outlive every Master that can reach them. What is given up is exclusion
between Masters, so a client writing during scan-out spoils its own pixels.
`Attached<I>` for an unconfined Master needs a `Quiet` only at teardown, and it
means "out of this Master's tables", which is far weaker than idle. A Stream
dies with its lease, so a power cycle means attaching again.

`C` says how the CPU may map it: `NoCpu` for GPU pools, or `Uncached` for
software pools and shared records, so there is no clean to forget. `ReadMap`
reads records another agent writes, with `load64` as one single-copy acquire
load, so a writer's 64-bit update is never seen torn.

**Rust's rule, and it's a strict one: never a `&T` into memory another agent
can write.** That is undefined behaviour, and a checked value could change
after the check. So a `Ring` copies out with `take`, and `Buffer` hands out
values rather than slices. Everything here is bounded: a `Ring` has a capacity
and refuses when full, an index from a peer is reduced to a slot, a peer's
position is checked by `consumed`, and `Buffer`, `SharedBuf`, `ReadMap` and
`Canvas` know their length. They hand out values for now: a `&mut [T]` while
`Cached` is sound, and will be wanted for speed.
SCMI's shared memory, a device's
completion queue and a peer's ring are all covered by this, and it's also how
rule 12's untrusted replies get validated exactly once.

## Capabilities and messages

**Decided.** A capability is a move-only wrapper round a slot number, with
its type on the Rust side:

| | Inside a domain | Across domains |
|---|---|---|
| Forge | private constructor | slot table |
| Move | Rust move (S05) | kernel moves the slot |
| Type | generic parameter | **doesn't cross** |

Types don't cross a domain boundary. A capability arrives as `Received`, with
the kernel's statement of what it is, and has to be claimed:
`claim_stream::<Dpu4>()` checks the instance and hands the value back on a
mismatch (`sim_main.rs`). This is rule 2's run-time half.

**Measured:** `Wire` needs every field to be `Wire` (S10), no padding (S18),
and every bit pattern valid. Interfaces are generated in the real thing,
since a `bool` or an enum needs a decoder that can refuse.

**Rule 4 was too strong.** "A client can't tell whether a Call lands on a
server or on firmware" holds for an Endpoint, with a mailbox or a Trap behind
a server. It can't hold for a Window: a load isn't a message. Window stays a
Call in the taxonomy, and 02 now says so.

## The kernel

All **decided**, none built.

- **Privilege:** the kernel runs at EL1 or S-mode, and assumes nothing above
  it is ours. Sky1 hands us EL2, which we drop; the Q8B's belongs to
  Qualcomm's hypervisor; K3's M-mode is OpenSBI. A stage 2 is a Sky1-only
  option, so the design can't lean on it.
- **Concurrency:** one lock, taken on entry, giving a `&mut Kernel`. It suits
  Rust and the checker, since `qk-core` is then single-threaded by
  construction. Twelve cores will strain it; that gets measured before it's
  replaced. Long operations already come in bounded units (`advance`).
- **TLBs:** on aarch64, broadcast `TLBI` with `DSB` needs no IPIs (from
  memory of the architecture, to be confirmed against the manual, along with
  the claim that the `DSB` also waits for accesses already in flight). RISC-V
  has no broadcast, so K3 needs an IPI to each hart. `advance` must therefore
  **drop the lock between units**, or a hart spinning on the lock with
  interrupts off could never answer. `Hal::tlb_clean` was already a poll, and
  the checker's TLBs were already asynchronous, so nothing else changes.
- **Object memory:** arenas with `index + generation`. No raw pointers and no
  intrusive lists in `qk-core`, which is what allows it to be `unsafe`-free.
  Each Domain's objects come from a quota it was given, so running out is its
  own problem. There is no kernel heap.
- **Translators and interrupt controllers** are in the kernel, since Stream
  and Line are kernel objects: SMMUv3 on Sky1, MMU-500 and a policed SMMUv3 on
  the Q8B, a RISC-V IOMMU on K3 if it can be used at all, and GIC or AIA. The
  interrupt controller is assumed always on **(inference)**.
- **A Line derives from a lease too.** Not in 02: a level-high line from a
  block that loses power can stick, so a Line is masked in `Severing`. Not
  yet in the checker.
- **Cache maintenance** on a large frame must not run under the lock.
  `qos` uses a syscall today. EL0 cache maintenance (`SCTLR_EL1.UCI`, from
  memory) would avoid that, and `DC IVAC` isn't available there, so `Stale`
  would use clean-and-invalidate.
- **Boot:** the generator writes a manifest of domains and grants, and the
  kernel builds them. There's no root task deciding the static fabric at run
  time. `Grants::take` is how the manifest becomes Rust values.
- **Run-time creation:** see below.

### Making things at run time

The manifest covers the static fabric. Applications start later, so Domains,
Endpoints and Signals can also be made at run time, and a Domain can be killed.

**Measured** (`check-domains`, 976,234 states, 8 flaws caught):

- **A Domain holds its own budget**, so there is no Quota object and the count
  stays at twelve. A child's budget moves out of its parent's, and kernel
  objects are paid for from their maker's. There is still no kernel heap.
- **`Own<R>` is a domain's capability to itself.** Nothing is made without one,
  and only `Own<CanSpawn>` makes domains, so which domains may is a grant.
  Whichever domain holds it is an ordinary one, not a root task (C01).
- **Only a parent can kill.** `Child` is move-only and can't be sent (C03,
  C04). A generation stops a stale capability killing a slot's next occupant.
- **Kill reaches all descendants**, and teardown is in bounded units, ending in
  the `domain_died` path the Lease checker covers.
- **Nothing is made under a dying ancestor**, a rule the checker forced. A
  child that teardown hadn't reached could otherwise make children faster than
  the kernel kills them, and a kill would never finish. Checking means walking
  the ancestors, so the tree's depth needs a limit.
- **A charge moves up.** What outlives a domain, as memory held by an unconfined
  Master does, is a pin. When a domain goes, its pins are charged to its
  parent, refunded when the Master stops. So a charge always rests on a domain
  that exists, and the root never goes.

An application has no generated `Grants`. `spawn` gives it one Endpoint, and it
asks over that for what it needs.

About twenty-five calls:

| Group | Calls |
|---|---|
| Capability | `close`, `attenuate` |
| Make | `domain_create`, `domain_kill`, `endpoint_create`, `signal_create`, `waitset_create` |
| Call | `call`, `recv`, `reply` |
| Signal | `signal`, `raiser` |
| Wait | `watch`, `wait` |
| Supply | `lease_mint`, `lease_end`, `lease_release`, `lease_done` |
| Derive | `window_mint`, `stream_mint`, `line_mint` |
| Memory | `mem_create`, `map`, `unmap` |
| Flow | `lend`, `retire` |
| Trap | `trap` |
| Thread | `thread_start`, `thread_stop`, `yield` |

## Calls, the wait and Links

The kernel's interface couldn't yet carry a session. A reply couldn't hold a
capability, a program with no lease couldn't block, and no ring could be built
over Memory. This pass fixes those. The design is for the system as a whole,
and the requests it answers are in [the kernel contract](../02-kernel-contract.md).

**Measured.** `check-ipc`, 7,159,896 states, 14 flaws caught. `check-link`, four
shapes of capacity and message size, 24 flaws caught. `sim_session`, real threads on a fake kernel.

### Calls carry capabilities both ways

A `Protocol` now has `Gives` and `Gets`, up to three capabilities each, and an
`ID`. A server has `recv`, which yields an `Incoming`.

- **A gift stays in its sender's slot until received.** So a failed call has
  nothing to hand back, and `call` returns it. If it left at `call`, a server's
  death would lose it (`GiftTakenAtCall`).
- **`call` reserves a slot for the reply's gift.** `Busy` comes from `call`, so
  a reply never fails for lack of room. Otherwise a client could fill its table
  and make a server lose what it sent (`NoReserve`).
- **A gift arrives as a `Result`.** The kernel states each capability's kind, and
  for Memory its right and size, and for an Endpoint its protocol. So a server
  gets `Mismatch` and answers: it is neither wedged nor fooled, and a read-only
  page can't be claimed as writable.
- **A dropped `Reply` answers `Gone`,** and so does a server's death. Neither
  depends on `Drop` running: the kernel's record does it (`DroppedReplyLeavesCaller`,
  `DeathLeavesCallers`). A reply to a dead caller gives the gift back, and a
  generation stops it landing on the slot's next occupant (`ReplyNoGeneration`).
- **The no-senders notice counts what's in flight,** or it fires with a sender
  alive (`InFlightNotCounted`). It's a source like any other, and watching after
  it happened still reports it (`WatchMissesPast`). This also answers Q-4.

### The one wait

**A WaitSet replaces Ring as a kernel object, so the count stays at twelve.**
A set has a capacity, paid for when it's made. Its members are sources: a
Signal, a Line, calls on an Endpoint, a lease's quiesce, no-senders, a child's
exit. Each has a key chosen by the program, and `wait` returns the ready keys
with why, or nothing if its deadline passed.

The queue can't overflow, and nothing can run out at interrupt time. A source
coalesces, so a member is queued at most once, and a queue as long as the
capacity is always enough. This is the answer to "the many-session wait is
open": no lists to walk, and cost proportional to what's ready.

There is no timer object. `wait` takes a deadline, and a program's timers are a
heap in its own memory. A `Clock` reads the counter with no system call.

**A wake is an edge, not a count.** Coalescing is what keeps the queue bounded, and
this is its price. Two calls can make one wake, and a call withdrawn by its
caller's death leaves a wake with nothing behind it. So a server takes with
`try_recv` until `None`, and never blocks in `recv` on a wake. It did at first:
`serve_desk` hung for ever on a client that died at the desk, which let a client
wedge its service on purpose. `check-ipc` couldn't see it, because its `recv`
returns `Nothing` and calls aren't one of its sources.

`Lease::wait` stays as it was: a lease is a source, so a driver with more to
wait on joins a set, and `Quiesce` still arrives at a point it chose.

A safeguard turned out not to exist. `TimeoutClearsQueue` left the state count
exactly the same, because a parked thread's queue is always empty: whatever
arrives wakes it first. So a timeout has nothing to lose, and the flaw is gone.

### Links

A `Link` is a session's channel, both ways. **Each side writes only its own
page and maps the peer's read-only.** A page holds that side's outgoing cells,
how far it has sent, how far it has read, and whether it's asleep.

That falls out of a rule: `attenuate` always loses a right, so two domains can't
both hold a page writable. It turns out better than what was asked for. A
hostile peer can't touch this side's numbers at all, only lie in its own, and
those are checked (`Corrupt`), and the kernel enforces the difference. It also
means each side funds its own page (CDS 5.11).

`Memory<R, Shared>` is cacheable, because CPUs are coherent with each other on
every chip here. Nothing makes it `Visible` to a Master, so it can't be attached
to one (I03). A `Signal` stays with its waiter: what moves is a `Raiser`, which
can raise and nothing else.

Going to sleep is a handshake, and the two fences in `qos.rs` are what make it
work. Without them both sides can sleep with a message outstanding, with the data
in memory (`NoFence`). `check-link` explores this with store buffers. It is a
model, one step per load or store, not the shipped code, since a race lives
between instructions.

A message goes whole, so a writer can be stuck with free cells: two needed, one
free. `sleep_on_room` sleeps on that, and `sleep_on_space` is its case of one.
Before it, `vcore`'s wait saw a ring with room and never slept, so a program
spun until the peer read. Every read raises while the flag is set, so a sleeper
can wake with too little and has to ask again.

### What this doesn't cover

- **`check-ipc`'s machine is small:** one Endpoint, one server, one waiter, one
  Signal, three slots. Several threads in one `wait` aren't modelled, and neither
  are calls as a wait source: the edge rule above rests on `tests/wait.rs`.
- **`check-link` models store buffering only,** which is the reordering that
  breaks this handshake. aarch64 and RISC-V allow more. It rests on the fences'
  semantics, and a real test needs a board, or a tool that models those.
- **`sim_kernel.rs` differed from the model once, and a soak found it.** A reply's
  gift stayed with the server until the caller ran, so a server dying in between
  took it back. `lease::ipc` moves it at the reply. It showed in 1 run of 300, so
  a few clean runs of a threaded test prove little here.
- **`sim_kernel.rs` has no address spaces,** so read-only mappings aren't
  enforced there. The types stop a `forbid` crate, and the kernel has to stop
  everyone else.
- **Costs are unpriced.** `sim_session`'s timing is a fake kernel on a host.
- **A server's table can fill.** `recv` leaves a call queued if its gift has no
  room, which blocks calls behind it. A server closes what it can't use, but a
  table limit per client isn't designed.
- **A wrong reply loses the gift.** If a server takes a client's gift and answers
  with the wrong capabilities, the client gets `Mismatch` and the gift has gone.
  That is the server's act, and a client gave it freely.
- **`audit.py` can't see `Link::open`.** The bound is set there and used elsewhere,
  so the function has no `unsafe` of its own. `sim_session`'s `hostile` covers it.
- **`Ring<T>`, for device rings, takes any capacity.** At a count's wrap, `%` by a
  non-power of two skips a slot. `Link` insists on a power of two, and `Ring`
  should.

## What the generator owes

`machc` now exists, and 06 says what it does so far. The list of what it owes:

- classes, instances, register accessors and typed `Decode` and `Encode`;
- lifecycles, as typestate for the supply server;
- `Visible` impls, from observed coherence;
- value tables, where a wrong value is fatal, such as the Q8B's SMR pairs;
- `Grants` per domain, and the kernel manifest;
- `Confined`, `Snoops` and `Within`, from the running system and not the
  silicon's data sheet;
- fixed window addresses;
- the confinement table (rule 9) and the trusted base it implies;
- the idle table: which idle states are allowed, given timers in use and
  which interrupts can wake which cores (incident 10, and 05).

And it has to check: no windows overlapping unless the description nests them,
no provider cycle, every supply reachable from a root, every Master's
translator supplied, **every page group inside one domain**, and a bound on
in-degree and teardown units, so the kernel's limits are computed rather than
guessed.

## The incidents, again

02's table was a paper test. Where this pass moved a row:

| # | Incident | Now |
|---|---|---|
| 1 | GPU read before five steps | Driver can't see the order. Provider's order is typestate (S16, S17) |
| 4 | Stale tiles | Tighter: writing after the clean is rejected (S01, S09) |
| 8 | RCSU read hung the board | Authority removed: only the supply server holds it |
| 10 | Timer stops in `_LPI` | Now a generator table, not a Lease |
| 11 | Firmware left DPU4 lit | `Inherited` runs both ways (S04, `sim_main.rs`) |
| 13 | SMMU has a power domain | Ordering checked, and a seeded flaw caught |

The others stand as they were. Row 12, the GPU and VPU, is still open, and
the design adds only that their translator's owner is in the trusted base.

## Limits of this pass

- **One author** designed the API, the attacks and the tests. The 42 rejected
  cases show it behaves as designed, and that is weaker than showing it sound.
  A review from the desktop design found holes all of them had missed.
- **`sim_hw.rs` is a fake kernel** of 35 lines.
- **The checkers' machines are small** and hand-built. A bug needing three
  streams, or two pools, wouldn't show. Three seeded flaws were first missed
  because the environment asked the kernel what it was testing.
- **No kernel exists.** Syscall costs, the single lock and `advance`'s units
  are unpriced.
- **Sky1's register offsets are checked against its specs (06). Q8B's and K3's own
  are still illustrative.** Instance structure and the supply chain are real.

## Open

Carried from 02, still needing a board: the shoot-down budget, a stream
aborted mid-burst, the GPU's AS page, and what masters xHCI, DMA-350, HDA and
the DSP.

New in this pass:

- How does a restarted provider adopt its leases? The Lease survives in the
  kernel, but nothing yet says who may take it over.
- Should the Line join the checker, with lease slot reuse?
- What limits the depth of the domain tree? Making anything walks it.
- Who may hold the right to pin a lease?
- What does a thread pool share of a window? `!Sync` views have no answer yet.
- Can the AML in the supply path be shrunk, one power resource at a time?
- Does the single lock last? To be measured, once there is a kernel.

## Requests from the desktop design

[The display system](../11-display-system.md) asked for these. Current state, including
what the merge audit found, is in [the kernel contract](../02-kernel-contract.md).

| Id | Request | State |
|---|---|---|
| Q-1 | Domains, Endpoints and Signals at run time, and kill | **Done** |
| Q-2 | Frame pools | **Done**, as many Loans on one Memory. AC-15 passes within 05's limits |
| Q-3 | Capabilities in replies, several per message | **Done**: above |
| Q-4 | Being told a client has died | **Done**, as a source. Above |
| Q-5 | Clock, timer, `wait` on Signals | **Done**: WaitSet, above |
| Q-6 | Who mints badges | Accepted. Not built |
| Q-7 | SchedContext budget and donation | Accepted. Not built |
| Q-8 | Adopting leases on restart | Withdrawn: holder death is already release |
| Q-9 | Bounded Ring, bounds on memory access | **Done** |
| Q-10 | 64-bit single-copy load on non-snooping memory | **Done** |
| Q-11 | Counted Memory holders | **Done** |

`retire_after` became `try_retire`, for anyone with a reference to it.

## Next

See 06: describe the rest of each chip, then the rest of the kernel manifest,
then `qk-core` from `experiments/lease`, booted under QEMU.
