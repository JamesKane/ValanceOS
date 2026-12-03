# 05. Storage

Status: draft 0, 2026-11-05. Nothing here is built or measured. Facts about flash are general knowledge from memory unless cited, and must be checked per device.

The file system assumes flash: SD, eMMC, UFS and NVMe (O-6). Working name: the **Store**. It is a user-space service, and its format is new. It draws on two designs already in this workspace: NeoVectra's `fsd` (after 9front's gefs) and todhchai's Taisce (after BeFS).

## What changes when the disk doesn't seek

File systems grew up around one fact: moving the head costs about 10 ms. Cylinder groups, elevators, read-ahead heuristics and in-place updates all answer it. On flash, that fact is gone and others replace it.

| Spinning-disk assumption | Flash reality | Design response |
|---|---|---|
| Seek time dominates | No seek. Reads take tens of microseconds on NVMe | No placement for locality of reads. No I/O scheduler beyond fairness |
| One head, one queue | NVMe has many queues; performance needs parallelism | Per-core submission. No global lock on the data path (S.7) |
| Overwrite in place is free | NAND erases large blocks. The FTL remaps, and random small writes multiply into garbage collection | Never overwrite. Append in large aligned segments (S.2) |
| Writes are cheap, media doesn't wear | Every write consumes endurance, and SD cards have little | Write amplification is a budgeted resource (S.5) |
| The disk stores what you wrote | Bit rot, misdirected writes, firmware bugs | Hash every block in its parent (S.10) |
| Sector writes are atomic, in order | Volatile caches. Cheap cards may reorder, or lie about flushes | One commit point, with a tolerance for lost tails (S.12) |
| Deleted data can be overwritten | The FTL keeps old copies; overwrite is meaningless | Delete by destroying keys (S.18) |
| Fragmentation is bad | Costs little in time, though request count still matters | No defragmentation. Extents where they arise naturally |
| 512-byte sectors | NAND pages are about 16 KiB | 16 KiB blocks *(prov.)* |

### The device spectrum

The hard part is that "flash" spans a thousandfold range. A design that only suits NVMe fails on the reference board's SD card.

| Class | Queues | Random write | Power-loss safety | Placement control |
|---|---|---|---|---|
| Consumer SD (UHS-I) | One | Very poor. A1 and A2 classes state a minimum | Usually none | None. Allocation-unit size in a register |
| eMMC, UFS | Few (UFS has queueing) | Moderate | Varies | Some have zoned variants (from memory) |
| SD Express, microSD Express | NVMe over PCIe: [up to 985 MB/s by spec](https://www.gsmarena.com/microsd_express_announced_with_up_to_985mb_s_speeds_better_power_effiency-news-35698.php), shipping parts are [PCIe 3.1 NVMe](https://www.gizmochina.com/2025/08/10/sandisk-launches-512gb-microsd-express-card/) | Good | Varies | As NVMe |
| Consumer NVMe | Many | Good, until the SLC cache fills | Usually none | Usually none |
| Enterprise NVMe | Many | Excellent | Capacitors | [FDP](https://www.snia.org/sites/default/files/technical-work/whitepapers/IntroductiontoStorageDataPlacementwithFDP.pdf), ZNS, Streams |

The common factor is that **all of them prefer large, aligned, sequential writes**, and none is harmed by them. That's the core design choice. Everything above the device can be the same; only segment size and placement hints differ.

We searched and found no evidence of consumer SSDs shipping FDP, nor of mainstream file systems using it. So FDP is an opportunistic hint, not a dependency.

## Architecture

```text
   clients: vcore::store, rc through Tree
        │ sessions (typed; bulk data in shared Memory)
 ┌──────▼────────────────────────────────────────────┐
 │ stored        one domain per volume                │
 │  Objects      files, attributes, queries, names    │  §Objects
 │  Trees        copy-on-write B+tree forest          │  §Trees
 │  Commit       transactions, snapshots, root ring   │  §Commit
 │  Segments     log allocator, placement, reclaim    │  §Segments
 │  Crypt        per-object keys, AEAD                │  §Encryption
 └──────┬────────────────────────────────────────────┘
        │ block session: rings straight to driver queues
 ┌──────▼─────────┐
 │ block drivers  │  nvme, sdhci, ufs, virtio-blk   (qOS drivers; Loans and Streams)
 └────────────────┘
```

- **S.1** The Store MUST run in user space as a restartable domain per volume, with no capability beyond its block session and what its clients hand it. It has no authority over the network or display. It is pure C23 with no direct hardware access.

## Segments: the media layer

- **S.2** All writes MUST go to **segments**: large, aligned, append-only regions, sized per device class. A block is never rewritten in place while the segment holds live data. The one exception is the root ring (S.12).
- **S.3** Segment size comes from the device: the SD allocation unit, an FDP reclaim unit, a ZNS zone, or a default of 4 MiB *(prov.)* for an opaque NVMe device. It is recorded per volume. The device profile is a parameter, not a code path (qOS rule 10).
- **S.4** Writes are classified at allocation into **placement classes**: `Metadata`, `Hot`, `Cold`, `Immutable`. Each has its own open segment, so data of like lifetime dies together and reclaim moves less. Classes map to FDP placement ids, ZNS zones or plain separate segments. Application files can declare intent (`Immutable` for packages, `Hot` for caches). *[Adapted: F2FS, log-structured file systems]*
- **S.5** Reclaim MUST pick segments by cost and benefit, and account for bytes moved. The Store MUST report device writes against host writes, its **write amplification**, as a first-class metric (AC-19). Budget: a sustained-desktop write amplification at the Store layer of no more than 2.0 *(prov.)*.
- **S.6** Freed segments MUST be reported to the device with TRIM or discard, batched, and after the commit that freed them.
- **S.7** The data path MUST be parallel. Each client session submits to its own device queue where the hardware has them, with no global lock in the read path. Readers take no locks, through epoch reclamation (gefs, Taisce). This rejects gefs's single writer, as Taisce did, and BFS's single-threaded metadata.
- **S.8** The block session MUST let a driver's hardware queues be reached with no copy: buffers are Loans on the Memory the client shared with the Store, on boards where the Master is `Visible`. On SD and other one-queue devices the same interface works, with depth one.
- **S.9** Trust in block drivers follows qOS rule 9. On Q8B, SD is in bypass, so its driver is in the trusted base. On K3, every DMA-capable driver is. The Store's hashes and encryption mean a compromised *non-DMA* path can't read or silently alter data, and they don't help against an unconfined Master, which can reach the Store's memory directly.

## Integrity

- **S.10** Every block's hash MUST be held by its parent, forming a Merkle tree to the root. A read that fails verification MUST return a typed error, never data. There is no `fsck`: the design has nothing to repair, and a verifier that only reads is provided.
- **S.11** Hash: BLAKE3 truncated to 128 bits, as Taisce chose, or the AEAD tag on encrypted volumes (S.17). Whether this is too slow for an SD-class core compared with XXH3 is V-9. First-party C23 or the upstream reference C implementation (with unused paths removed) fits directly with zero external build tooling.

## Commit

- **S.12** The on-disk state advances only through one commit: all new blocks are written, a flush completes, and a new root record is written to a ring of root slots, with a sequence number and a hash, then flushed. On mount, the newest valid slot wins. Rotating through slots avoids wearing one location, and survives a torn root. *[Proven: ZFS uberblocks, gefs's redundant commit]*
- **S.13** The Store MUST tolerate a device that lost writes it acknowledged, within reason. Each root names the previous root. Mount MAY fall back along that chain if verification of the newest fails, and it reports what was lost. Cheap flash does lie: it's a design input, not a corner case. A volume MAY enable a read-back check before a root is published.
- **S.14** Metadata changes are a batch of messages (insert, delete, blind delta) applied atomically, as in gefs and Taisce. The transaction API is this batch, so the tree engine can change without clients noticing (V-8).
- **S.15** Durability is stated, per transaction:

  | Level | Guarantee on return | Cost |
  |---|---|---|
  | `Ordered` | Atomic and ordered: after a crash the transaction applied entirely or not, and later ones didn't apply without it. May be lost | No flush |
  | `Durable` | As `Ordered`, and it survives power loss | One commit and flush |
  | `Volatile` | None; contents may vanish on crash, for scratch data | No log |

  The default is `Ordered`, with a group commit every 5 s *(prov.)*.
- **S.16** A client transaction MAY span several objects, within limits on size and time. A multi-file atomic update, such as installing a package or saving a document with its index, is one call. This is what Unix can't express, and why applications use `rename` tricks. Long-running transactions are refused rather than allowed to pin segments.

## Encryption

Flash makes confidentiality harder and copy-on-write makes it easier. An FTL keeps stale copies that no overwrite reaches, while CoW never rewrites a block under the same nonce.

- **S.17** Volumes SHOULD be encrypted by default, with an AEAD, using a unique nonce per block write, and the tag stored in the parent pointer in place of the hash. *[Adapted]* This gives tamper detection, not only corruption detection, and it avoids XTS's limits. Keys come from the Key service (G.16) and never appear in a client.
- **S.18** Each object MAY have its own key, wrapped by its parent's. **Secure deletion is destruction of the key.** Per-application keys mean that removing an app removes its data, even from flash cells the FTL still holds. Snapshots that reference a key keep it alive, and that is stated in the UI.

## Objects

- **S.19** The Store holds **objects**: contents plus typed attributes. A directory is an index from UTF-8 names to objects. Names are normalised for comparison only, and stored as given. Objects have 64-bit ids that are never reused. *(Normalisation form: open.)*
- **S.20** Symbolic links are a kind of object. They were kept for ported build tools under P.9, which is retired, so whether they stay is open (V-34). No hard links: one entry, one object, which keeps rename and parent lookups simple (NeoVectra). Reference-counted clones (reflinks) exist instead, since CoW gives them for free.
- **S.21** Small attributes are stored inline, and declared indices and **live queries** are provided as in BeFS and Taisce: a query is a session that delivers a change stream. Desktop search, mail-as-files and recent-documents build on this rather than crawling. Indices are maintained in the same transaction as the change they describe. *[Proven: BFS; Adapted: on CoW]*
- **S.22** Mapping is through Pager Memory (Q-13). The Store is the pager for its files, and a mapped file shares its pages with the cache. `Private` mappings copy on write. Writing through a mapping lands at a commit, so it isn't durable until a transaction says so.
- **S.23** Inline data: values below about 2 KiB *(prov.)* live in the tree with no data block. Many desktop files are tiny, and this avoids a 16 KiB block per file. Compression, where enabled, is per extent. `lz4_flex` is measured at 0 dependencies, and compressing also reduces wear.
- **S.24** The cache lives in the Store, is charged to it, and yields under memory pressure (Q-21). Read-ahead is sequential-detect only, since a wrong guess costs little on flash and a right one saves a request. There's no attempt at elevator ordering.

## Trees

Decided: **a copy-on-write B+tree with a per-transaction in-memory delta buffer**, following Taisce (S.14 keeps the choice reversible, V-8).

The argument, from Taisce §4: live queries are read-heavy, and every Bε point read merges buffers. Real Bε gains need nodes of hundreds of KiB, and gefs's 16 KiB nodes see little. With batching, a CoW B+tree rewrites each dirty node once per group, not per operation.

NeoVectra chose Bε and has a working implementation with measurements of its own. On flash the argument for Bε is stronger than on a desktop-RAM workload, since it reduces write amplification directly. So V-8 is a measurement to make, not a position to defend. A segment log with batched node writes already removes most of the difference: both designs write whole nodes sequentially.

From gefs, in both projects: one key-value forest holds everything; a snapshot is a root; deadlists find what can be freed in time proportional to the change; epochs reclaim without locks.

## Snapshots

- **S.25** A snapshot is a retained root, costing no copying. They are used for: atomic system update and rollback (G.12), dated read-only history (Plan 9's dump), undo of an application's session, and consistent backups. Each MAY be named and exposed read-only in a namespace.
- **S.26** Retained snapshots hold space and block reclaim. The Store MUST report what each costs, and policy MUST expire them under pressure before a volume fills, rather than failing writes.
- **S.27** A full volume MUST remain able to delete. A reserve is kept for this, a known CoW trap.

## Authority

- **S.28** A file capability names one object or subtree, with rights: read, write, create, delete, snapshot, attributes, map, execute. Rights only fall (`attenuate`). The Store has no owners or modes as authority. Modes were stored data for the shim alone (P.9, retired), and are expected to go (V-34).
- **S.29** Applications get a private store by default, and reach anything else through a powerbox pick (CDS 5.4) or a Grant (CDS 5.6). A selector can name a future object.
- **S.30** Revoking a capability fails the session's objects with `Revoked`, as CDS 5.9 says. Writes in flight commit or abort as a whole.
- **S.31** Quota: space is charged to the capability's account, so one application can't fill the volume for others (CDS 5.11).

## Foreign formats

- **S.32** The system volume is always the Store. FAT32 and exFAT serve the EFI system partition and interchange, and ISO 9660 serves install media, as separate small servers (NeoVectra ADR-0025). `fatfs` is measured at 3 dependencies, depth 1. exFAT has patent history worth checking (from memory). The Store's servers present the same interface, so `vcore::store` doesn't care.
- **S.33** Removable media is mounted by a user's action and its capability goes to the application that asked. It isn't auto-mounted into a global tree.

## Failure

| Failure | What clients see |
|---|---|
| Store crash | Sessions fail with `Gone`. `vcore` reconnects, and open objects resume from the last commit. Unflushed `Ordered` work is reported lost |
| Power cut | Mount at the newest valid root, with no repair step |
| Bad block | Typed error on that object. Others carry on |
| Device gone | Volume goes `Offline`. Clients get `Gone` and may retry after return |
| Block driver crash | Requests in flight fail and are retried by the Store, since all writes are idempotent appends |

- **S.34** The Store MUST declare this reset behaviour, per CDS 16.13.

## How this will be tested

The approach comes from qOS's Lease checker and NeoVectra's power-cut test: a pure core with hardware behind a trait.

- **S.35** The Store's commit, segment and tree code MUST run on a host with a fake device, as `experiments/lease` does.
- **S.36** A **commit checker** MUST explore crash states exhaustively on a small volume: every subset of unflushed writes that a device could have persisted, including reordering, torn writes and a device that dropped a flushed write. Every state must mount, and must show a prefix of committed transactions. Each safeguard is removed in turn, and the checker must catch that (AC-18).
- **S.37** A shadow-model fuzzer compares the Store to an in-memory model under random operations (gefs's `fuzz.c`, Taisce).
- **S.38** A device simulator models flash with a real FTL, to measure write amplification under a trace of real desktop use, on each device profile.
- **S.39** Real cards MUST be power-cut tested on a rig. Cheap SD cards are the threat model, and a simulator encodes only what we expect.

## Open

- V-8 tree engine. V-9 block hash.
- Reclaim policy under the SD class: how much free space to hold back?
- Is 16 KiB right on SD? Block size against small-file cost, and qOS page size.
- Multi-device volumes, RAID: no design, and left out of the first format, with room reserved.
- Name normalisation and case sensitivity: exact match recommended, with a query-level folding index.
- Verified boot: a signed root hash for the read-only system tree (G.12).
- Compression of `Immutable` data at install time, using a stronger codec. `ruzstd` has 0 dependencies. Its compressor needs checking.

## Prior art

| Source | Taken | Left |
|---|---|---|
| gefs (via NeoVectra 11, ADR-0025) | Key-value forest, batched messages, deadlists, epochs, root redundancy, shadow-model fuzzing | Single writer; 512-byte inline limit |
| Taisce (todhchai) | Typed attributes, indices, live queries, BLAKE3-in-parent, B+tree argument | Be-compatible details |
| F2FS, log-structured file systems (from memory) | Multi-head logging, cost-benefit cleaning, alignment to device units | In-place node area |
| ZFS (from memory) | Uberblock ring, end-to-end hashes in parents | Size; licence; its porting layer |
| [SNIA on FDP](https://www.snia.org/sites/default/files/technical-work/whitepapers/IntroductiontoStorageDataPlacementwithFDP.pdf), [FDPFS](https://bvbvf1.bib-bvb.de/vufind/PrimoRecord/cdi_ieee_primary_10779575) | Placement classes map to FDP hints. FDPFS reports up to 34% lower write amplification | Dependence on FDP |
