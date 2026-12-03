# 06. The machine description

Status: draft 1 (2026-12-03). `machc` (`tools/machc/machc.c`) turns a description of a chip into a checked C23 kernel manifest (`<chip>_manifest.c`) and a markdown report (`<chip>-report.md`), and refuses a chip that doesn't check out. Nothing it produces has run on bare-metal hardware yet; the `virt` manifest boots under QEMU (`make test-kernel`). The Rust crate generation results below are from the original qOS pass.

**Result: the hand-written chip crates are gone.** `experiments/shape` now
builds from generated `classes`, `sky1`, `q8b` and `k3` crates, for aarch64 and
riscv64, and everything that passed before still passes.

| Measured | Result |
|---|---|
| Compile-fail cases, on generated crates | 52 of 52 rejected |
| Attacks from a `forbid` crate | 54 blocked, 9 argued harmless |
| Sim, and hostile-number tests | pass |
| Trust facts against the hand-written crates | identical, plus Sky1's three other DPUs |
| Hot path with `ret` | aarch64 8 (C 9), riscv64 8 (C 8) |
| Bad descriptions | 43 of 43 rejected for the right reason, each with a passing control |
| Verbatim Rust | 12 lines, all on the Q8B |

The trust row matters most. A dropped `Confined` might fail no test, so every
`Confined`, `Visible`, `Snoops` and `Within` was diffed against what was
written by hand.

## The language

Lines, and blocks in braces. A sample, with the content real:

    for n in 0..5 {
      instance dpu{n} class LinlonD6 type Dpu{n} {
        regs 0x14010000+{n}*0x70000 0x20000
        master through via smmu_mmhub
        sees Clean NoCpu Uncached observed S linlon-dpu/08
        needs pd_dpu{n} aclk{n}
        domain display
      }
    }

Four things are deliberate:

- **`Confined` can't be written.** It is worked out from `master`, `via` and
  `tables`, so it describes the running system (rule 9). The Q8B's display says
  `master bypass via apps_smmu` and comes out unconfined. K3's report prints
  **No device wall on this chip** from its description alone.
- **Coherence needs a source.** `sees` with no `observed` is an error, because
  a claim with no source is how `_CCA` got in (rule 11).
- **Maps are imported, not typed.** A mistyped address would make every check
  pass on fiction, so `tools/import_maps.py` takes them from the devicetree,
  the Q8B's dumped firmware devicetree, and the K3 manual.
- **A supply says how it is reached.** `supply mvs0 ... through videocc` makes
  the provider's path part of the graph, so a clock controller inside the rail
  it helps to manage is checked, not assumed.

## What it checks

| Check | Runs on | Rejects |
|---|---|---|
| Overlap | **every block on the chip** | windows that collide, unless identical or declared to nest |
| Page groups | described instances | a page split across domains |
| Group membership | described instances | a member outside its group, or in another domain |
| Register range | typed instances | a register outside its window |
| Supply graph | described supplies | a cycle, a supply with no root, or no provider |
| Translators | described Masters | a Master through nothing, or a translator with no supply |
| Rule 11 | typed instances | coherence with no source |
| Proof | typed instances | an unconfined Master whose class can't prove it stopped |
| Bundles | described instances | more supplies than the limit |
| Grants | domains | a port on nothing, or in the wrong domain |
| Domain tree | domains | not one top, no parent, an unknown parent, a cycle, deeper than 8, or a parent with no `Own<CanSpawn>` |
| Timers | timers | one that stops in an idle state with none always on |
| Coverage | **every block**, on a chip that says `coverage complete` | a block nobody claims, an `unclaimed` block that's claimed or doesn't exist or gives no reason, a window with no `source` |
| Stated in full | a chip that says `coverage complete` | an instance in a domain with no block, a window silent about its lines, a domain with no budget or image, a budget with no `Own` |
| Calls | a chip that says `coverage complete` | an endpoint with no server, two, or no client, a domain calling itself, calls that go round, a firmware function held twice |
| Lines and streams | every instance that states them | a line with two owners, a stream used twice on a translator, or streams on what isn't behind one |

**Overlap and coverage are the only checks that cover a whole chip.** The rest run
on the instances each chip describes, out of 46, 284 and 172 distinct blocks. So a
graph check passing says that much of the chip is sound, no more.

A window has to hold all of a block to claim it, so a mistyped base leaves the
block unclaimed. **Sky1 is `coverage complete`:** all 68 of its blocks are claimed, by
71 instances, each with a source, and nothing is `unclaimed`. Q8B and K3 don't claim
completeness yet.

The importer had been dropping blocks. It read `reg` a line at a time, so a property
over several lines kept only its first window, and a bare `0` made it discard a node.
That hid 22 blocks: each PCIe controller's ECAM, RCSU and message windows, and the
GIC. Overlap and coverage had been passing on an incomplete chip. `sky1.dtsi` also has a
typo, `0x0a0600340`, nine digits in a 32-bit cell, corrected in the importer as a
named erratum, since a map is never typed.

Claimed isn't the same as driven. The new instances have no class or type, so the
generated Rust didn't change by a byte. A claim says who owns a window and what
it needs.

## Parents

Only a parent can kill, so who is whose parent decides who can supervise whom.
A `domain` says `under` its parent, or `top`:

    domain root as RootGrants top {
      own own CanSpawn
    }
    domain display as Grants under root {

A parent gets a generated `Child` for each child, so supervision is in the types,
and it has to hold `Own<CanSpawn>`: one that could kill a crashed service and never
restart it isn't a supervisor. The limit of 8 is provisional, and it's there
because making anything walks the ancestors.

## What it found

On first running over all 550 imported blocks:

- **The Q8B's raw map has 73 overlaps and 132 shared pages.** Almost all are one
  serial engine listed as `spi`, `i2c` and `serial`. Treating identical ranges
  as one block with alternative personalities leaves 36 shared pages and
  **one real overlap**: the GPU's clock controller inside the GMU's range. That
  is a fact `05` had from the board, found again from raw data.
- **`k3.rs` had a real mistake.** It granted the VPU to the console's domain. The
  hand-written crate compiled, and no test noticed.
- **The language needed `group`:** one domain owning everything in a range.

## Classes

Sky1's classes are written out from their specs, under the specs' names. What
they replaced wasn't only wrong numbers:

| Was | Is | Would have |
|---|---|---|
| VPU `irq_clear` at `0x14` | That's `JOBQUEUE`. An interrupt is acknowledged per LSID, in `LIRQVE` | Rewritten the job queue on every interrupt |
| VPU `host` at `0x18` | That's `IRQVE`, read-only. The doorbell is `IRQHOST`, per LSID | Rung nothing |
| VPU `quiet`: a bit at `0x1c` | No such register. Now `JOBQUEUE` empty and every core's `CORELSID` field idle | Proved something unrelated |
| GPU `flushed`: `AS_STATUS` clear | That says no MMU command is running, not that the GPU has stopped | **Freed memory the GPU was still reading** |
| DPU `status.scanning`, one bit | A mode in `[2:0]`, where 3, 4 and 5 are lit | Misread a lit display |
| DPU `kick` at `0x18` | `GCU_CONFIG_VALID0` at `0xD4` | Rung nothing |

**A proof of quiet is the most dangerous line in a class,** because it's what lets
an unconfined Master's memory be reused, and until now no proof had ever run. Each
now runs in `sim_main`, with each condition failing on its own. Both rest on
inference, and it's marked in `classes.mach`:

- **GPU:** no register says "stopped reading memory". The proof is the firmware
  halted or disabled, the GPU idle, and the L2 off and settled, from the suspend
  order in `panthor/03` 3.7.1.
- **VPU:** that a `CORELSID` field of `0xF` means idle is the spec's own inference.
  With `NCORES` at 0 or above 8 the proof fails, because a register reading zero
  must not pass by having nothing to check.

A mistyped offset passes every other check, as a mistyped address would, so
`docs/evidence/classes/check.py` looks up each of the 247 registers in the spec's
own tables. `mutants.py` beside it breaks the classes 18 ways, and each is caught.

## The manifest

What the kernel builds at boot, for a chip that's stated in full: domains, supplies,
instances and grants, in `runtime/manifest`. It's plain `static` data linked into the
kernel, so nothing parses it. A manifest with holes in it would be believed, so
`machc` writes one only for a `coverage complete` chip, which today means Sky1:
14 domains, 72 supplies, 71 instances, 4 endpoints and 35 grants.

**Slots have one source.** `Grants::take` hard-codes slot numbers, so `port(2)` is only
true if the kernel put that port in slot 2. `machc` works out each domain's grants
once and writes both from that list, and `experiments/manifest` reads the slots back
out of the generated Rust and compares them.

**`Manifest::validate` doesn't trust `machc`.** It's a second statement of the rules on
the finished tables, with no heap, for the kernel to run at boot. Its tests break each
rule in the real Sky1 tables, and `docs/evidence/manifest/mutants.py` breaks the
description and the generator 17 ways, and `calls.py` the endpoint rules 12 more.

Interrupt lines are GIC SPI numbers, and SPI and GSIV differ by 32 and sit side by
side in the spec tables. `check.py` holds each of the 60 lines to the number in its
own instance's row or devicetree node, and 26 supplies to the clock and reset headers. Stream IDs have no such check: the tests pin a sample.

Not done yet:

- **Budgets are provisional.** Nothing says what a domain needs.
- **11 of 14 images are `pending`.** The manifest names an image and contains none:
  a bundle supplies it (07), and a test holds the two to each other.
- **One Endpoint a protocol.** Two pairs on one protocol can't be described yet.
- **`Trap` has never run.** The type and the grant exist, and no kernel answers it.
- **Untyped instances have no address.** Windows of instances with no class aren't
  placed, because nothing maps them yet.
- **Entropy (Q-22).** A seed can't be in generated source, because it would be
  the same on every board. It comes from the loader (07).
- **Nothing consumes this.** No kernel builds from it yet, and `validate` has only
  run on the host.

### Who answers a call

A domain holds `p endpoint P` to call, and `p server P` to answer. A call blocks, so
what can go wrong is waiting for ever, and that's what's checked: an endpoint nobody
answers, a domain calling itself, and calls that go round. The last also keeps a
service from calling a client (CDS 6.25), by structure and not by care.

Firmware is never called through a bare Endpoint: a Trap sits behind a server, for one
function, with no number to aim it elsewhere (04, rule 4). So describing the servers
changed the domains. `power` held `scmi_smc` and `mbox_pm` and called them, which
would have been the supply server waiting on itself. They're now `scmi`, under it,
which holds the Trap for `0xC2000001`. `acpi_engine` is `aml`, also under it, which puts
the AML interpreter's foreign bytecode in a domain of its own (G, 04). Provisionally,
`scene` answers `Handover` under `root`, until Session Authority exists.

## What the reports say

Each chip gets a report: confinement, the trusted base, each supply's depth and
dependents, and a teardown bound.

| | Sky1 | Q8B | K3 |
|---|---|---|---|
| Masters described | 15 | 8 | 9 |
| Unconfined | 4 | 4 | **9, all of them** |
| Largest bundle | 5 supplies | 2 | 1 |
| Teardown bound | 240 units | 45 | 39 |

Sky1's largest bundle has 5 supplies, and the checker's kernel has room for 2
parents, so a real kernel needs a larger limit or nested bundles. The teardown
bound is a formula, two units per dependent and one per lease, that hasn't been
checked against `advance` at this scale.

## What it doesn't do

- **Most of Q8B and K3 isn't described.** See above. Sky1's devicetree lacks the
  display and GPU, which come from ACPI, so those are entered by hand with a
  source. It also lacks what only the specs list, such as the audio island, XSPI,
  GPT and DP. Coverage means the map, so those aren't checked as missing.
- **Two facts are unsettled, and marked in `sky1.mach`:** who switches the FCH domain,
  so `fch` has no path, and whether the peripheral DMA is behind an SMMU, so it's a
  fourth unconfined Master. The devicetree has no SMMU nodes, so that one needs the
  board's IORT. Only PCIe x8 states a power domain.
- **Sky1's classes hold fixed offsets only.** Most of a DPU sits in slots found
  at run time, so `LinlonD6` is its GCU, and `start` and `stop` are the mode word
  alone. A real stop takes the blocks down first (`linlon-dpu/03`), which needs
  the discovered slots. `check.py` compares offsets and names, not access or bit
  fields, and those were only read across by hand. The K3 and Q8B classes outside
  `classes.mach` are still illustrative.
- **Two proofs rest on inference.** See Classes.
- **The idle table is mostly a list.** One check is real. Which core may use
  which state, given which Lines are critical, isn't worked out.
- **Peers have no syntax.** The 12 verbatim lines are the DSP's stop handshake,
  a lifecycle over a foreign peer rather than registers.
- **Levels aren't described.** A rail's levels are a note.
- **`observed` is free text.** The check is that a source is named, not that it
  says what's claimed.
- **The manifest isn't finished.** See The manifest.
- **A check only covers what it was written for.** `machc`'s own controls show
  each check can fail. They don't show the list is complete.

## Next

`qk-core` boots under QEMU from `machine/virt.mach` (09). Sky1 has the same manifest
and no kernel for it yet. Q8B and K3 can follow Sky1 to `coverage complete`.
