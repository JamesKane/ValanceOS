# 01. The Sky1 as a system of objects

This is the evidence for the object model: what is on the chip, what
talks to what, and by which mechanism. Facts carry a source. A claim
marked **(inference)** is ours and unverified. The same questions are asked of
two other chips in 05.

Sources:

| Tag | Where |
|---|---|
| V | `../VectraOS-swift/docs/boards/orangepi-6-plus/README.md`, measured on the board |
| S | `../chinese-wall/specs/` (`sky1-soc`, `linlon-dpu`, `linlon-vpu`, `panthor`, `zhouyi-npu`) |
| D | `../linux/arch/arm64/boot/dts/cix/sky1.dtsi` (BSD-3-Clause) |

## The chip is a network of processors

A Sky1 is not a CPU with peripherals. Nine separate bodies of code run on
it, seven of them on processors or in worlds we don't control, and each
is reached through a message boundary.

| Processor | Runs | AP reaches it by | Source |
|---|---|---|---|
| 12 AP cores (4 A520, 8 A720) | us | shared memory, IPIs | V, D |
| TF-A at EL3, same cores | vendor firmware | SMC (PSCI; SCMI function `0xc2000001`) | V, D |
| OP-TEE, secure world | vendor firmware | SMC | V |
| PM processor | vendor firmware | mailbox pair + SCMI shared memory | S |
| Security engine (SE) | vendor firmware | mailbox pair, register channel | S |
| Audio DSP (HiFi5) | unused so far | mailbox pair, FIFO channel | S |
| Sensor hub (SFH) | vendor firmware | mailbox pair, FIFO channel | S |
| GPU's MCU | `mali_csffw.bin` | shared-memory interface + doorbell pages | S |
| VPU cores | vendor `.fwb` | shared-memory queues + `IRQHOST` doorbell | S |

The NPU takes task control blocks from a command pool and has no firmware
in the sources read so far, so it is a state machine, not a peer.

## Eight boundary shapes

Every crossing on the chip takes one of these shapes.

| Shape | What crosses | Sync | On failure | Sky1 instances |
|---|---|---|---|---|
| **Window** | a load or store | yes | **SError, or a hung bus and a power cycle** | every register block |
| **Line** | one level or edge | no | coalesces | 512 SPIs; mailbox, DPU, GPU interrupts |
| **Event** | (device, event) as a posted write | no | dropped if unmapped | MSI through the GIC-700 ITS at `0xe050000` |
| **Slot** | up to 128 bytes, one outstanding | request and reply | timeout | 8 one-way mailboxes, 11 channels each |
| **Queue** | descriptors in DRAM, plus a doorbell | no | stalls | NVMe, xHCI, CSF rings, VPU queues, SMMU and ITS command queues |
| **Master** | a device's own memory transaction | no | SMMU event, or nothing, or on the Q8B a hung SoC (05) | DPU, NPU, GPU, VPU, PCIe devices |
| **Trap** | registers, into a higher exception level | yes | error code | PSCI, SCMI over SMC, OP-TEE |
| **Supply** | a condition held, not a message | held | see Window | 22 power domains, SCMI clocks, S5 and FCH resets, Q-channels |

These reduce to four behaviours, which is what a kernel has to offer:

| Behaviour | Shapes | Meaning |
|---|---|---|
| **Call** | Window, Slot, Trap | a request with an answer |
| **Signal** | Line, Event, doorbells | "look now": idempotent, coalescing, no payload worth keeping |
| **Flow** | Queue, Master | bulk through shared memory, with ownership passed by protocol |
| **Supply** | Supply | a condition someone depends on for as long as they hold it |

The first three are familiar from every capability microkernel. **Supply
is the one existing kernels lack**, and it causes the worst failures on
this board.

## The graph is not a tree

One display engine, DPU *n* (S `linlon-dpu/08`; DPU4's values confirmed
from its DSDT, V):

| Edge | To |
|---|---|
| Registers | `0x14010000 + n × 0x70000`, 128 KiB |
| Interrupt | SPI 316 + 2n |
| Masters | 5 stream ids on the SMMU at `0x0B1B0000`: 6n, 6n+1, 6n+3, 6n+4, 6n+5 |
| Clocks | `aclk` 44 + n; pixel clocks 33 + 2n and 34 + 2n |
| Power | SCMI domain 6 + n under DT; an ACPI power resource under ACPI |
| Resets | `rcsu_reset` and `ip_reset`, both in the S5 controller |
| Control block | its own RCSU, 0x10000 below |
| Video out | two pipelines into DP controller *n* |
| Shared fate | its AEU has the same power domain and `aclk`, and takes stream 6n+2 |

That is at least seven distinct parents. A device tree shows one, the
address path, and hides the rest in properties. Under ACPI they are
spread across `_CRS`, `_DSD`, `CLKT`, `RSTL`, IORT and AML.

## Coherence is part of the boundary

Who sees a write depends on the path, and no table states it reliably.

| Agent | Sees CPU caches? | Consequence | Source |
|---|---|---|---|
| DPU | never, whatever `_CCA` or the SMMU say | scan-out memory must be clean or write-combined | S |
| GPU | DSDT says yes (`_CCA` 1), and **that's wrong** in practice | ACE-Lite with non-cacheable mappings | S, V |
| VPU | no | clean before it reads, invalidate after it writes | S |
| NPU | no | Normal non-cacheable; Device memory ran ten times slower | V |
| GIC ITS | no | tables and commands must be cleaned | V |
| Display SMMU | yes, and a barrier is still needed before it reads a command slot | | V |

## Who can reach what

Authority over memory follows Master edges, so it can be computed. On
this chip it is uneven.

| Master | Translated by | Confined? |
|---|---|---|
| PCIe devices | SMMU `0x0B010000`, 65,536 ids one to one | yes |
| DPU, AEU, NPU, ISP, CBD | SMMU `0x0B1B0000` | yes |
| **GPU** | its own MMU, no SMMU (S `panthor/11.4`) | **only by whoever owns its page tables** |
| **VPU** | its own MMU, 40-bit physical entries, no SMMU (S `linlon-vpu/00 §0.3`) | **only by whoever owns its page tables** |
| xHCI, DMA-350, HDA, DSP | not established | **open** |

The two cases differ in a way that matters to a kernel:

- **GPU:** the AS slots are at `0x2400`, in a page of their own, away from
  the control block (`0x0`) and the doorbells (`0x80000`). A kernel could
  keep that page and let the driver have the rest. **(inference:** the MCU
  firmware's behaviour isn't audited, so this needs a test on the board.)
- **VPU:** `MMU_CTRL` sits in the same 64-byte block as the `IRQHOST`
  doorbell, so no page split exists. Either the VPU driver is trusted
  with all of memory, or every doorbell goes through a mediator.

## Sub-page hazards

A 4 KiB page is the finest thing an MMU can protect, and the hardware's
danger is finer than that. From the GPU's RCSU only `0x218` and `0x304`
may be read (V). A peek at RCSU `0x218`, reset `0x400` and `0x800`, and
TF-A's SCMI memory through a cacheable mapping hung the board until a
power cycle; which read did it is unknown (V). So below a page **only the
language, or a mediating service, can protect anything**.

## What the descriptions get wrong

| Claim | Truth | Source |
|---|---|---|
| GPU `_CCA` = 1 | treat as non-coherent | S, V |
| `PPRS._STA` bit 12 says on | the rest of `_ON` hasn't run | V |
| `enabled_by_gop` = 0 on all five DPUs | DPU4 is lit | V |
| SBSA watchdog refresh frame refreshes | only a write to `WOR` does | V |
| AML's SCMI agent provides clocks | answers NOT_FOUND for every clock | V |
| DSDT names `I2C0.UXC0`-`UXC3` | they don't exist | V |
| Generic timer is always running | it stops in `_LPI` power-down | V |

So a description is **a claim, not a fact**, and the model has to keep
what the firmware said apart from what was observed.
