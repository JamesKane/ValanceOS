# 05. Two other boards

Status: draft 1. The model and design were built from one chip, so this asks
whether they were really about that chip. Nothing here ran on any of the boards.

**Result: the object model held, and four parts of the design didn't.** The
vocabulary, the eight shapes and the Lease's ordering survived two very
different chips with no new kernel object. But `04` had taken things from Sky1
that aren't general. It assumed a translator could stop any Master, that a
deadline could always win, that blocks get their own pages, and that a Class
carries its coherence. Each is fixed below, and `02` and `04` are corrected.

The two tests aren't worth the same. **The Q8B is a real test**: it has run a
full desktop and each hazard below cost someone power cycles. **K3 is a paper
test**: the board is on order, nobody here has run on it, and most of its
specs are marked "not started". It can show a misfit, and it can't show a fit.

Sources:

| Tag | Where |
|---|---|
| Q | `../AbyssBSD/docs/boards/radxa-dragon-q8b/`, measured on the board |
| K | `../chinese-wall/specs/spacemit-k3/` |
| M | `../spacemit-docs-chip/en/key_stone/k3/`, SpacemiT's public manual |
| T | vendor `k3.dtsi`, GPL-2.0 OR MIT, which the K3 spec lists as readable. Its five power-domain names are from `k3_pmu.h`, GPL-2.0: facts only |
| A | `../AbyssBSD-Rust/docs/adr/0017-rv64-reference-board-bpi-sm10.md` |

## What qOS promises on K3

**As shipped, qOS has no device wall on K3.** No Master is confined, so every
DMA-capable driver can reach all of memory, and each is in the trusted base.
Domains still isolate CPU code from CPU code, and the language still holds
inside a domain. A device, or a compromised driver of one, is not contained.
The generated confinement table must say so, and nothing built on qOS may claim
otherwise for this board. This holds until K3's IOMMU or IOPMPs are shown to be
usable. K3 stays a supported target on those terms.

## Three chips

| | CIX Sky1 | Qualcomm SC8280XP (Q8B) | SpacemiT K3 (BPI-SM10) |
|---|---|---|---|
| ISA | aarch64 | aarch64 | **riscv64** |
| What's above us | nothing: EL2 is ours | **Qualcomm's hypervisor** owns EL2 and polices SMMUs (Q) | OpenSBI in M-mode (K) |
| Translators | 2 × SMMUv3, ours | MMU-500 × 2, ours but policed; SMMUv3 reserved by firmware (Q) | RISC-V IOMMU, disabled, PCIe only (T) |
| Interrupts | GICv3 + ITS | GICv3 + ITS (Q) | AIA: APLIC in MSI mode, IMSIC (K) |
| TLB shootdown | broadcast | broadcast | **IPI to each hart** |
| Supply reached by | SMC, mailbox, AML | RPMh, direct GDSCs, SCM; ACPI's PEP is unusable (Q) | direct MMIO clocks, power over SBI MPXY (K, T) |
| Peers | PM, SE, DSP, SFH, MCU, VPU | ADSP, CDSP, GMU, video, secure world (Q) | 2 × RT24, GPU firmware, VPU (M, K) |
| Cores | 4 + 8, one ISA | 4 + 4, one ISA | 8 + 8, **differing ISA** (K) |

## Rule by rule

| Rule | Q8B | K3 | Verdict |
|---|---|---|---|
| 1 Graph, not a tree | Fits. ACPI's `GPU0` holds MDSS, GPU, GMU and video in one device, the opposite of a tree of real things | Fits | Holds |
| 2 Instances are types | Fits | Fits | Holds |
| 3 Eight shapes | No new shape; see below | Same | Holds, with a strain |
| 4 Four behaviours | Fits | Fits | Holds |
| 5 No Window without a Lease | Fits exactly: a clock controller read with MMCX off resets the SoC (Q) | No incident to test it | Holds |
| 6 Derivation follows hardware | Fits: GPU SMMU in CX with its client (Q) | Fits | Holds |
| 7 Coherence with memory | **Changed.** CDSP needs cacheable, the reverse of what Sky1 taught | **Changed.** Keyed on instance | Amended |
| 8 Memory is a Loan | **Changed.** Shared mappings, Master-to-Master hand-over, stream stop | **Changed.** No stream stop | Amended |
| 9 A translator's owner | **Changed.** Bypass counts as unconfined. Traps that take addresses | **Worse than any case yet** | Amended |
| 10 Deviation is a class | Fits | Measured: one VPU driver, a parameter for AV1 | Holds |
| 11 Firmware's word is a claim | Fits, and harder: `_CCA`, PEP, SPCR's IRQ, `_AEI` all wrong (Q) | Fits: manual gives the IOMMU a window of `0x09D0_0000`, devicetree 4 KiB | Holds |
| 12 Foreign objects are messaged | Fits, and extends: a peer can't be forced | Fits | Holds |

## Shapes

Rule 3 said a new device adds instances, never a new shape. Every boundary
found on these chips fits one of the eight, including several that looked as
if they wouldn't:

| New thing | Fits as |
|---|---|
| IPCC (Q) | Line |
| GLINK in SMEM, FastRPC (Q) | Queue, with a Signal |
| RPMh commands (Q) | Slot |
| SCM, with its interrupted and resume protocol (Q) | Trap |
| SBI MPXY and RPMI (K, T) | Trap into a Queue |
| IMSIC (K) | Event: on K3 every wired interrupt becomes one |
| RPMh votes with levels (Q) | Supply, whose condition has a level |

Two strain it. A **hardware mutex** (TCSR on Q; `Spinlock` at `0xCAC9_1C00`
on K) is a Window by mechanism, and no message crosses: it is mutual exclusion
with a foreign peer, which none of the four behaviours describes, and a dead
peer holding it can't be revoked. And **a policed Window**: on the Q8B a store
to the SMMU is seen by a hypervisor, and its reply to a bad value is a reset.
Neither needs a new shape. Both say the table describes mechanism better than
meaning.

## What broke

### 1. "The kernel aborts the Stream"

`04` severed a Stream by aborting it and waiting for it to drain. That needs a
translator between the Master and memory, and on these chips there often isn't
one to use.

| Master | Sky1 | Q8B | K3 |
|---|---|---|---|
| Display | confined | **bypass**: firmware's stream match, left alone (Q) | own `LCD_MMU`, in a shared page (M) |
| GPU | own MMU | confined, with a caveat below (Q) | own MMU **(inference)**, no IOMMU (T) |
| Video | own MMU | confined: apps SMMU (Q) | own MMU, no IOMMU (K, T) |
| PCIe | confined | SMMUv3 firmware keeps (Q) | mapped to an IOMMU that's disabled (T) |
| SD, USB | open | **bypass** (Q) | no mapping (T) |
| DSPs | open | confined, through context banks (Q) | n/a |
| UFS, GMAC, DMA | open | n/a | no mapping (T) |

The Q8B's GPU needs that caveat. The fault isolation verified on the board was
with msm in the kernel, and the GPU's command processor switches TTBR0 itself.
If a user-space GPU service builds those tables it owns the translator, and by
rule 9 it is in the trusted base there too. `machine/q8b.mach` describes `Gpu`
as confined, which is true only if the kernel builds them.

**So on K3 as shipped, no Master is confined, and every DMA-capable driver is
in the trusted base.** The kernel's wall against devices doesn't exist there.
The IOPMPs in the manual (M) are the one lead: their configuration is marked
Secure, and whether they could confine anything from S-mode is unknown.

Measured: `WaitForUnconfined`, the rule as `04` wrote it, sticks in one step.
`Clear` waits for a Master to stop, and only the cut can stop it, which waits
for `Clear`. The fix is the `Loose` state (04). In the API, `retire` exists
only on `Confined` Masters, and the rest need a `Quiet` proof about that
Loan (B01, B02, B13).
`DriverLies` confirms what that proof rests on: without rule 9's trust, a
Master reaches freed memory.

### 2. "A deadline always wins"

`04` made every lease end with no one's cooperation. On the Q8B, PAS `shutdown`
of a running DSP hangs the SoC, so a forced end can't be allowed (Q).

Measured: `ForcePeer` reaches exactly that hang. The fix is `Pinned`: at the
deadline the kernel stops all it can, then says the supply must stay on. So
property 7 changes, from "every lease ends" to "every lease reaches an answer",
and a pinned lease is an answer. `ParentIgnoresPin` shows it must reach the
parents too. In the API, `pas_shutdown` exists only on `Peer<Stopped>` (B05).

### 3. "A block gets its own page"

Sub-page hazards were Sky1's exception. On K3 they're the norm.
`experiments/boards/pages.py`, from the manual's map:

    172 named blocks, 24 pages hold more than one
    76 blocks are smaller than a page

Nine UARTs share a page. Four mailboxes do. `LCD_MMU` shares one with `LCD_TOP`
and `LCD_DSI`, which is Sky1's VPU problem across a whole display subsystem.
And the page at `0xD428_2000` holds the ICU, the AP PMU (marked Secure) and the
CPU Config Unit, with the warm-boot entry point.

The fix is a **page group**: one lease and one domain for everything in a
page, with the language separating them inside it (`Within`, B12). The
generator has to reject a split. So the finest unit of isolation on K3 is
often not a device, and the model's "one driver, one domain" doesn't apply.

### 4. "A Class carries its coherence"

`Visible<M>` was keyed on the class. It's a property of the path, as `01` said
and `04` forgot, and it isn't one-way either: Sky1's GPU claims coherence and
lacks it, and the Q8B's CDSP is declared non-coherent and needs cacheable
memory, with graphs failing otherwise (Q). `Visible` is now keyed on the
instance (B04).

### Smaller changes

- **Value hazards.** On the Q8B a wrong *value* is fatal: CBAR type 0 or an
  unlisted SMR pair resets the SoC with no dump (Q). `Encode` is now separate
  from `Decode`, and those types have constants and no constructor (B06, B07).
- **Device addresses.** An address given to the ADSP needs the stream's low
  bits above bit 32, or its first access hangs the SoC, with no SMMU fault
  (Q). `DevAddr<I>` comes only from a Loan (B08, B09). This also amends 01's
  table: a Master's failure can be a hang.
- **Memory that moves differently.** GPU to display with no CPU between
  (`Loan::pass`, B10, B11), live sharing with the CDSP (`SharedBuf`, B03), and
  frame pools, where several Masters hold Loans on one Memory (04, B15–B19).
- **Traps that take addresses.** SCM's PAS calls take physical addresses (Q),
  and MPXY shares memory (K). Firmware behind them is a Master, and scoping by
  function range doesn't contain it. Rule 9 now says so.
- **Privilege.** Only Sky1 gives us EL2, so a stage 2 can't be part of the
  design, and 02's MTE and MPAM idea is one chip's extra.
- **TLBs.** RISC-V has no broadcast, so K3 needs IPIs, and `advance` must drop
  the lock between units (04). The checker's TLBs were asynchronous already.
- **Cores.** K3's A100 harts lack H and have 1024-bit vectors against 256 (K).
  A thread can't simply migrate, so a core has a class, and a SchedContext
  names which. Those harts stay stopped at first, as AbyssBSD-Rust decided (A).
- **Interrupts and idle.** On the Q8B the always-on timer's SPI doesn't wake a
  powered-down core, and vsync sent to a sleeping core missed flips (Q). So
  the idle table has to cover Lines as well as timers.
- **Scan-out memory** must be contiguous and below 4 GiB on the Q8B, and
  allocating it late failed after a long uptime (Q). A Master declares such
  limits, and its pool is reserved at boot.
- **A supply server's Windows aren't all roots.** See 04.
- **Windows nest.** ACPI's GMU resource contains GPU CC (Q), so "no overlaps"
  became "none the description doesn't nest".

## What held

- **The Lease core.** Its ordering needed no change on any chip. One lease
  state and one dependent state were added, and the same code runs all seven
  scenarios below.
- **A lease as a stack frame**, the two rules in `04`, and the crate split.
- **Twelve kernel objects.** Peers, page groups, levels and hand-over are all
  covered without a thirteenth. A peer is a dependent, and a level stays
  between holder and provider.
- **One driver across chips.** `drv_vpu.rs` builds once against the generated
  `classes` crate, names no chip, and links to Sky1's and K3's instances. AV1 is a parameter.
- **Moving the supply sequence to a server.** This was decided on Sky1, and
  the boards make the case: the three supply chains share nothing, and the
  driver's `Lease::acquire` doesn't change.
- **The portable layer.** `qos`, the classes and all three chip crates build
  for aarch64 and riscv64 from one source, with only `hw` differing. A
  three-register path costs what C does on both (`attacks.sh`).

## Enforcement

| Measured | Result |
|---|---|
| Compile-fail cases | 52 of 52 rejected: S01–S18, B01–B19 from these boards and the desktop's needs, C01–C05 for run-time creation, and I01–I10 for calls, the wait and Links |
| Attacks from a `forbid` crate | 54 blocked, 9 argued harmless |
| Safe functions taking a number that reach memory | 8, each with its bound recorded (`audit.py`) |
| Hot path with `ret` | aarch64 8 (C 9), riscv64 8 (C 8) |
| Page groups on K3 | 24 pages, 76 sub-page blocks |

**A review from the desktop spec found holes these figures had hidden.** `Ring`
had no capacity, and `Ring::take`, `SharedBuf::load` and `store`, and
`Buffer::fill` and `peek` were safe functions with no bounds check, so a `forbid`
crate could reach arbitrary addresses. `Quiet` wasn't tied to a Loan. All are
fixed, the sim tests hostile numbers against guard words, and `audit.py` now
fails on a function like these (tried on a copy with one added back). It can't
say a recorded bound is correct.

The Lease checker, every state of each scenario (`experiments/lease`,
`run-all.sh`, about 8 minutes):

| Scenario | Shape | States | Actions fired | Worst teardown |
|---|---|---|---|---|
| `sky1` | SMMU in its own power domain | 15,743,568 | 57 of 57 | 16 units |
| `q8b-gpu` | SMMU on the same supply as its client | 15,719,616 | 57 of 57 | 16 |
| `q8b-mdss-dsp` | Master in bypass, and a peer that can't be forced | 25,994,848 | 55 of 55 | 17 |
| `k3` | No translator at all | 9,990,304 | 54 of 54 | 14 |
| `sky1-pool` | Frame pool: confined DPU, unconfined G720 | 6,946,476 | 53 of 53 | 13 |
| `q8b-pool` | Frame pool: display in bypass, confined GPU | 7,040,220 | 53 of 53 | 13 |
| `k3-pool` | Frame pool: neither confined | 2,862,828 | 49 of 49 | 11 |

The pool scenarios have two Masters on one Memory, with `lent` as a set, counted
holders, a client that can die, a GPU on its own supply, and the display's
Stream minted again after a power cycle.

All seven hold, and all 25 seeded-flaw runs are caught. `SecondLendReplaces`
keeps `lent` as one stream, and reaches the bug the set prevents: the GPU
lends, the display's Loan replaces it, the display retires, the memory is freed
and the GPU's DMA lands on it.

Twice a seeded flaw first came back **not caught, with the same state count as
the baseline**, and both times the checker was at fault, not the flaw.
`DriverLies` was invisible because the fake hardware let `retire` take an
address back from a device with no translator. `FreeOnAnyDeath` was invisible
because `Touch` asked the kernel's record who held the memory, the very record
under test. So the environment now keeps its own truth, and a matching state
count is treated as a failed test.

In these scenarios the properties are those of 04, with two changed: every
ending lease reaches an answer, which may be `Pinned`, and a dead domain's
memory comes back unless an unconfined stream still holds it, which is a safe
leak.

## Limits

- **K3 is paper**, as above. Its power-domain, display and IOMMU specs are
  "not started", some K3 rows above rest on a vendor devicetree, and "own MMU"
  for its GPU is inference. AbyssBSD-Rust also plans to boot through UEFI and
  ACPI, where firmware owns the plumbing (A), which would make K3's supply
  chain look quite different from the one here.
- **The Q8B rows are from notes**, not from running this design.
- **Stopping an unconfined Master means cutting it mid-burst.** The checker
  treats that as survivable, and whether the bus agrees is for each board.
- **The Q8B's and K3's descriptions are partial** (06), and most register
  offsets in them are illustrative. `Quiet` trusts a bit that nobody has checked means
  what the class says it means.
- **The pool scenarios use one Memory.** With two the run outgrew 27 GB
  unfinished, so a bug needing two pools wouldn't show. Per-Master rights and
  the frame protocol aren't modelled: the kernel doesn't order frames.
- **The hypervisor's rules are only what's been tripped over.** An exact-pairs
  table covers known cases, not its whole policy.

## Open

- Can K3's IOMMU or IOPMPs confine anything from S-mode? That would lift the
  limit stated above.
- Does a device fault on the Q8B's apps SMMU behave as the Lease needs, given
  the DSP case that hangs with no fault?
- Who may hold the right to pin? Any holder of it can refuse a power-off.
- Is a hardware mutex shared with a peer a Window, or does it need saying
  something more?
- If K3 boots through ACPI, does the supply server keep its role, or does
  firmware?

## Next

`machc`, now built (06), describes all three chips and generates what the
hand-written crates held.
