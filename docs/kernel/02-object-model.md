# 02. The object model

Status: draft 2. Nothing here has run on hardware. The language-level
half is tested by `experiments/enforce` (see 03). The Lease protocol is
checked by `experiments/lease`, the Rust design is in 04, and 05 tests the
whole against two other boards, which changed rules 7, 8 and 9.

## The idea

An **object** is anything with private state, reachable only through
ports. A Linlon-D6, the PM processor's firmware, a kernel object and a
user-space server are all objects. They differ only in what enforces
their boundary: silicon, a bus, the MMU, or the compiler.

This is objects in Kay's sense, messages between sealed things, and not
in the sense of class hierarchies. The model has no implementation
inheritance. The hardware has none either: a Linlon-D6 doesn't extend a
Mali-D71, it conforms to most of its register model and differs in
stated ways.

## Vocabulary

| Term | Meaning | Sky1 example |
|---|---|---|
| **Class** | A design: register layout, ports, lifecycle | Linlon-D6, CIX mailbox, PL011 |
| **Instance** | A class placed on a chip, with its addresses and ids | DPU4, `mbox_ap2pm` |
| **Port** | A typed point of connection, provided or required | DPU4's `aclk` |
| **Link** | A connection between two ports; the machine is a graph of these | stream 24 → display SMMU |
| **Fate group** | Objects that share a supply and so fail together | DPU*n* and AEU*n* |
| **Capability** | An unforgeable right to use one port | a Window on DPU4 |
| **Lease** | A capability that is only valid while a supply holds | see below |
| **Loan** | Ownership of memory passed to a Master until it is retired | a framebuffer in scan-out |
| **Message** | Plain data plus capabilities, crossing a port | an SCMI request |

Sketch of a description (the syntax isn't settled, the content is real):

    class LinlonD6 {
      provides regs:  Window(128K, device)
      provides irq:   Line(level-high)
      provides dma:   Master[5](addr: 40, snoops: never)
      provides out:   Video[2]
      requires aclk:  Supply(clock)
      requires pxclk: Supply(clock)[2]
      requires power: Supply(power)
      requires rcsu_reset, ip_reset: Supply(reset)
      lifecycle { Inherited | Off -> Powered -> Clocked -> Running }
    }
    instance dpu[n in 0..5]: LinlonD6 {
      regs  @ 0x1401_0000 + n * 0x7_0000
      irq   -> gic.spi(316 + 2n)
      dma   -> smmu_mmhub.stream(6n, 6n+1, 6n+3, 6n+4, 6n+5)
      aclk  <- scmi_clk(44 + n)
      pxclk <- scmi_clk(33 + 2n), scmi_clk(34 + 2n)
    }

## The rules

1. **The machine is a graph, not a tree.** The address path is one edge
   kind among many. Attach, suspend, resume and shutdown orders are all
   derived from the graph (AbyssBSD's G3, taken further).
2. **Instances of the static fabric are types.** What is soldered down is
   known when the system is built, so a stream for DPU3 and one for DPU4
   are different types. What is discovered (PCIe, USB) is typed by class,
   and its instance is a generated brand.
3. **Every port has one of eight shapes and one of four behaviours**
   (01). A new device adds instances, never a new shape.
4. **The kernel offers exactly the four behaviours**: Call, Signal, Flow,
   Supply. Through an Endpoint, a client can't tell whether a Call lands on
   a server or on firmware behind a mailbox. A Window is a Call in the
   taxonomy only: a load can't be made to look like a message.
5. **No Window without a Lease.** A register window is derived from the
   lease on what powers it. Ending the lease unmaps the window first. A
   stray access is then a page fault in one process, not an SError and a
   power cycle. This turns the chip's worst failure into its most
   ordinary one.
6. **Capability derivation follows the hardware graph.** Revoking a
   supply revokes everything that depends on it, in graph order. seL4's
   derivation tree tracks where memory came from; this one tracks what
   the hardware needs in order to stay alive.
7. **Coherence travels with memory.** A buffer's state (cached, clean,
   device-owned) is part of its type, and a Master instance declares what it
   can read. It is a property of the path, not the design: one class can
   differ between chips. Nothing trusts `_CCA` or a devicetree.
8. **Memory given to a Master is a Loan.** One Memory may carry Loans from
   several Masters at once, so a frame can be rendered, scanned out and
   captured with no copy, and the kernel doesn't order them: which Master
   owns a frame at any moment is a user protocol's business. A CPU that holds
   a Loaned buffer loses it until the Loan is retired, unless the memory is
   shared on purpose, either with a Master that snoops or through a
   non-cacheable mapping, when neither side may assume it holds still. The
   pages outlive every holder and every Master: if a domain dies they aren't
   reused until each Master has stopped, by the kernel if a translator is in
   the way, and otherwise only when the block is reset.
9. **A translator's owner has its Master's authority.** The confinement
   table in 01 is a build output. It describes the running system: a stream
   firmware left in bypass is unconfined, whatever the silicon can do. An
   unconfined Master is declared as such, and whoever drives it is listed in
   the trusted base. So is any firmware reached by a Trap that takes
   addresses, because that firmware is a Master too.
10. **A deviation is a class or a parameter, never a runtime board test.**
    Sky1's watchdog is not an SBSA watchdog, it is a class that refreshes
    through `WOR`.
11. **Firmware's word is a claim.** Each object records what was claimed
    and what was observed. A lifecycle begins at `Inherited`, because
    firmware leaves things running (DPU4 is scanning out, the PCIe SMMU
    is enabled), and the first step is to look.
12. **Foreign objects are only ever messaged.** The PM processor, TF-A,
    the SE and the GPU's MCU are peers we can't inspect. Their replies are
    untrusted input, like anything a device writes to memory.

## Leases

The new mechanism, so the one that most needs attacking.

- A provider (a clock or power service, in user space) creates a Lease
  for a holder. While it holds, the provider guarantees the condition.
- A Window is minted from a Lease. So are a Stream and a Line. The kernel
  knows these edges and nothing about clocks or power: it sees a generic
  dependency. Several supplies join in a bundle, a lease with no provider.
- **To end a lease**, the provider asks: the kernel posts `quiesce` to
  each dependent with a deadline. Holders stop and release.
- **At the deadline** the kernel acts: it unmaps dependent Windows, shoots
  down TLBs, sets dependent Streams to abort, and only then tells the
  provider it may cut the supply.
- **The provider has a deadline too.** Without one, a stalled provider of a
  child lease blocks its parent forever (found by the checker).

The kernel stays small because it enforces order and policy stays
outside. The kernel never learns that domain 21 is the GPU.

`experiments/lease` checks the ordering in every reachable state of a small
machine (04). The unproven parts: how long the shoot-down takes, and whether
Sky1's bus survives a stream being aborted mid-burst. Core idle and hardware
clock gating are no longer Leases (04), so an idle transition's budget no
longer applies.

A Lease guards against the kernel's and the drivers' mistakes. The PM
processor can still cut a supply on its own, and that remains an SError.

Two things a deadline can't do, both found on other boards (05). An unconfined
Master can't be aborted, so it is stopped by the cut itself, and its memory
waits for a reset. A foreign peer can't be forced at all, so the deadline ends
in a Pinned lease: the kernel has stopped what it can, and the provider must
leave the supply on. A condition can also have a level, as an RPMh rail does,
which stays between holder and provider.

## Kernel objects

| Object | Behaviour | Replaces in Zircon or VectraOS |
|---|---|---|
| Domain | | process, VMAR, handle table |
| Thread, SchedContext | | same |
| Memory | | VMO, with coherence state |
| Endpoint | Call | channel |
| Signal | Signal | port packets, doorbells, interrupt objects |
| WaitSet | Signal (gathers them) | port, `epoll`; replaces Ring, see 04 |
| Window | Call (to silicon) | MMIO resource + physical VMO |
| Line | Signal (from silicon) | interrupt, MSI |
| Stream | Flow (from silicon) | BTI, IOMMU domain |
| Trap | Call (upward) | SMC resource, scoped by function range |
| Lease | Supply | **new** |

Twelve kinds. Flow needs no object of its own: a ring is a library over Memory
and Signal, and a device's is Memory and a Stream. Bus enumeration, AML, SCMI, clocks, power policy and every
driver stay in user space.

The boot manifest makes the static fabric. Domains, Endpoints and Signals can
also be made at run time, each paid for from the maker's budget, which a Domain
holds. Budget isn't a thirteenth object. Only a parent can kill a domain, and
a kill reaches all its descendants (04).

## Where each thing is enforced

Each invariant has a primary enforcer and, where it crosses a domain, a
backstop. **A compiler can't protect a domain from another domain's code,
and a kernel can't see inside a page.** Neither layer is enough.

| Tier | Enforced by | Reaches | Can't reach |
|---|---|---|---|
| Silicon | MMU, SMMU, GIC, exception levels | whole domains; confined Masters | sub-page; GPU and VPU |
| Kernel | capabilities, leases, revocation | every domain crossing | inside a domain |
| Language | the type system | **everything inside a domain, including sub-page** | other domains; firmware |
| Generator | checks on the machine graph | the whole machine, at build time | run time |
| Run time | validating what crosses from a foreign object | device-written data | |

| Invariant | Language, inside a domain | Kernel, across domains |
|---|---|---|
| Can't forge | private construction | handle table |
| Can't duplicate | move-only | no DUPLICATE right. Stream, Lease, Line and Window can only move. Memory, Endpoint and Signal can be attenuated, always losing a right or gaining a badge |
| Powered before touched | typestate | Window needs a Lease |
| View can't outlive supply | borrow | revocation cascade |
| Loan must be retired | `must_use` only: dropping one is a leak | **kernel's loan record** |
| Coherence | `Buffer<State>` | Memory's mapping attributes |
| Right instance | instance in the type | badge on the capability |
| Register access | generated accessors | **none: sub-page** |
| Execution context | context tokens | n/a |
| Only data crosses | `Wire` bound | kernel copies bytes, moves handles |

## Alternatives considered

| Model | Used by | Strength | Fails on Sky1 because |
|---|---|---|---|
| Handles to kernel objects, driver tree in user space | Zircon, croi, VectraOS | proven here, on this board | Nothing models Supply. Ordering lives in each driver, which is why mali's five steps are a comment and a convention |
| Untyped memory, static capability distribution | seL4, CapDL | strongest derivation and revocation, formally verified | Derivation tracks memory, not hardware dependency. Keep its revocation discipline; change what it follows |
| Class tree with inheritance | IOKit, BeOS/KaOS nodes, newbus | familiar, simple matching | One parent per node, against DPU*n*'s seven. Inheritance misdescribes IP revisions |
| Language as the only wall | Singularity | no MMU cost | Masters, firmware and the sub-page hazards ignore the language. Its channel contracts are worth keeping |
| **Port graph with leases (this one)** | new | fits every case below | More description to write and check. Leases and generated types are unproven |

Prior work to read before going further: Barrelfish's Sockeye and
decoding nets (a formal language for SoC address spaces, the closest
thing to rule 1), Singularity's channel contracts, Hubris's static task
model, Genode's sessions, and Tock's capsules.

## Test against what actually went wrong

| # | Incident on this board | The model's answer | Tier |
|---|---|---|---|
| 1 | A GPU register read before five steps: SError, power cycle | Lifecycle typestate; Window needs a Lease | Language, kernel |
| 2 | Watchdog reset the board at 30 s | Its own class (rule 10) | Generator |
| 3 | DPU's five streams need one translation; 6n+2 is another block's | `Master[5]` as one port; the AEU a separate instance | Generator |
| 4 | Stale tiles: the DPU doesn't snoop | Rule 7 | Language |
| 5 | Two SCMI transports; AML's agent returns NOT_FOUND | Clock and power are Supply ports; which link serves each is description, invisible to clients | Generator |
| 6 | ITS read stale tables | ITS is a non-snooping Master of kernel memory: rule 7 applied inside the kernel | Language |
| 7 | NPU ran 10× slow on Device memory | Mapping attributes come from the Master's declared needs, and no client chooses them | Kernel |
| 8 | RCSU read hung the board | Sub-page: generated accessors offer only `0x218` and `0x304`; Device mapping fixed by the Window kind | Language, kernel |
| 9 | `_STA` said on, `_ON` hadn't run | Rule 11: claimed and observed kept apart | Run time |
| 10 | Generic timer stops in `_LPI` | A timer holds a Supply edge on its core's power state, so an idle state that would break it needs the GPT lease first | Generator, kernel |
| 11 | Firmware left PCIe SMMU on, DPU4 scanning | `Inherited` as a lifecycle state; RMR as a Loan that firmware made | Run time |
| 12 | GPU and VPU unconfined | Rule 9 makes it visible; doesn't fix the VPU | **Partly open** |
| 13 | `SKY1_PD_MMHUB_SMMU` puts the SMMU itself in a power domain | The SMMU is an object with a Supply, and everything translated through it depends on that | Generator |

Twelve of the thirteen have an answer. Row 12 is a hardware limit: the
model can state it, and can't remove it. Rows 1, 4, 8, 10, 11 and 13 have since
moved, as 04 records, and some are now checked or compiled. None has run on a
board, and writing them down is not the same as running them.

## Open questions

- Is excluding clock gating and core idle from Leases (04) enough, or does
  Supply still need a cheap tier?
- Should the kernel own stage 2 on Sky1? EL2 is free there (V) and nowhere
  else (05), so nothing may depend on it.
- Is the GPU's AS page really sufficient to confine it (01)?
- What masters xHCI, DMA-350, HDA and the DSP, and through what?
- Could Sky1's MTE and MPAM carry part of this: tags for Loans, MPAM
  partitions for fate groups? Only as an extra on that chip (05).
- Should rule 1's graph checks be proved rather than tested? Lean is
  installed, and the graph is small enough.
