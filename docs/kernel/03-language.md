# 03. Choosing the language

> **Superseded (2026-12-03, V-27): switched to modern C23.** The `../klinux` kernel spikes (`../klinux/spike-summary.md`) measured the same Kay-style capability object model and Lease/Window revocation across C23, C++23, Rust, Odin, and Embedded Swift. C23 led on kernel IPC speed (159 vs 213 ring-0 cycles per send; 1,613 vs 1,786 per round trip), produced the smallest `.text` (16.5 KB vs 33.3 KB), required zero runtime hooks, and kept exhaustive per-operation coverage via tagged unions with `-Wswitch-enum -Werror -fno-jump-tables`. The active Valance codebase has been rewritten in C23; the historical enforcement probe below is kept as record.

**Original qOS recommendation: Rust, provisionally.** Ada was measured and came second.
SPARK's prover, the part that could overturn this, was not: GNAT is
installed, `gnatprove` is not, and Fedora doesn't package it. See "What
would change this". The design in 04 to 06 went ahead on Rust.

## Method

The model's invariants became 18 programs, each built from a real Sky1
hazard, each written in Rust, Ada, Embedded Swift, C++, Zig and
Odin in that language's best idiom. Each has a bad variant that breaks the invariant
and a control that doesn't. A compiler scores only if the control
compiles and the bad variant doesn't, and each rejection's error text
was read for the right reason. Two false results were caught that way.

Everything is in `experiments/enforce`, and `run.py` reproduces it.

| Language | Version | Flags that matter |
|---|---|---|
| Rust | 1.99.0, stable | case crate has `#![forbid(unsafe_code)]`, `panic=abort`, `-O` |
| Swift | 6.4.1, Embedded | `-strict-memory-safety -Werror StrictMemorySafety`, Swift 6 mode, experimental `Lifetimes` |
| Ada | Ada 2022, GNAT 16.2.1 | `-gnatwa -gnatwe` (less unused-entity warnings), with `driver.adc` on driver units. No aarch64 target here, so x86-64 |
| Zig | 0.16.0 | `ReleaseSmall` |
| C++ | C++26, GCC 16.2 | reflection, `-Wall -Wextra -Werror` |
| Odin | dev-2026-09 (`a2fb372b7`) | `-vet-shadowing -vet-using-stmt -vet-cast -warnings-as-errors`, `-o:speed` |

## Results

✓ the compiler rejects the mistake. ✗ the mistake compiles.

| # | Mistake | Hazard | Rust | Ada | Swift | C++ | Zig | Odin |
|---|---|---|---|---|---|---|---|---|
| E01 | Forge a capability | no authority | ✓ | ✓⁴ | ✓ | ✓ | ✗ | ✗ |
| E02 | Duplicate a stream | two owners | ✓ | ✓ | ✓ | ✓ | ✗ | ✗ |
| E03 | Use a capability after giving it away | | ✓ | ✗ | ✓ | ✗ | ✗ | ✗ |
| E04 | Read a GPU register before bring-up | SError | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| E05 | Skip a bring-up step | SError | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| E06 | Keep a register view past its lease | SError | ✓ | ✓ | ✓¹ | ✗ | ✗ | ✗ |
| E07 | Drop a Loan unretired | device still DMAs | ✓² | ✗ | ✗ | ✗ | ✗ | ✗ |
| E08 | Touch a buffer while lent | corrupt scan-out | ✓ | ✗ | ✓ | ✗ | ✗ | ✗ |
| E09 | Give the DPU an unclean buffer | stale tiles | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| E10 | Write a read-only register | hung bus | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| E11 | Out-of-range constant in a field | | ✓³ | ✓ | ✗ | ✓ | ✓ | ✓ |
| E12 | DPU3's stream to DPU4 | wrong instance | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| E13 | Sleep in interrupt context | | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| E14 | A pointer in a cross-domain message | | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| E15 | Overlapping windows in the machine | | ✓ | ✓ | ✗ | ✓ | ✓ | ✓ |
| E16 | Share a core-local object | data race | ✓ | ✗ | ✓ | ✗ | ✗ | ✗ |
| E17 | A queue on the wrong discovered device | wrong instance | ✓ | ✓ | ✗ | ✓ | ✗ | ✗ |
| E18 | Raw MMIO, bypassing the model | everything | ✓ | ✓⁴ | ✗ | ✗ | ✗ | ✗ |
| | **Rejected, of 18** | | **18** | **14** | **13** | **12** | **9** | **9** |

1. Needs the experimental `Lifetimes` feature. A `~Escapable` lease also
   couldn't be consumed even once nothing depended on it.
2. Qualified, below. No language here has true linear types. The design
   no longer uses this trick (04).
3. Qualified, below.
4. Qualified, below: a child unit gets round E01, and E18 rests on a
   blocklist.

**Runtime cost: none, in any of them.** The whole GPU bring-up through the
capability and typestate layer compiles to the same 8 aarch64 instructions
as raw C pointers in five of the six (`cost/run.sh`; Zig needs
`-fomit-frame-pointer` to match, and C++ was built by clang with the
reflective `send` removed, since GCC here has no aarch64 target). Ada has
no aarch64 target here either, and on x86-64 it matches C at 3
instructions, provided the MMIO helpers are `Inline_Always` in the trusted
build. So the choice can rest on enforcement
alone. One caution from the design pass: `asm!` for MMIO, with the address
computed, cost 13 instructions against C's 8. With the offset as an
immediate it is 7 (04).

## Reading the table

**The total understates the gap, in one way.** A rejection only holds if
it can't be walked around. In Zig, `const g: Gpu(.ready) = .{};` (E01)
defeats every typestate row, and in Odin a plain `g: Gpu(Ready)` does. In C++ one `reinterpret_cast` does (E18). In
Swift, an `unsafe` expression does, though it leaves something to grep
for. Rust's crate-level `forbid` closes that door in one line, and Ada
nearly does with 18 restrictions in a configuration file. That is the difference between
a convention and an enforcement. For this project E18 is the most
important row in the table.

**The total overstates the gap, in another.** E11 and E15 are compile-time
evaluation, and a generator produces those checks anyway. E18 in Swift
could be a build rule that bans `unsafe` in driver modules. That puts
Swift at 16, and the honest gap to Rust is E07, E17, and reliance on an
experimental feature for E06.

**Swift was better than expected.** Move-only types, typestate and
`Sendable` all held under Embedded mode. Swift also has an edge the table
doesn't show: outside `unsafe` code a `~Copyable` deinit should always
run (not tested here), while Rust's `mem::forget` is safe.

**Zig** is excellent at comptime (E14 and E15 were the shortest to write)
and has no ownership story. Without private fields it can't even hold a
capability. Its comptime suits a generator's job, not this model's.

**Ada** was the surprise, and beat its reputation here: 14, without its
prover, and with no experimental features. Its wins came from long-standing
language rules:

- `type T (<>) is limited private` gives no copy, no declaration without
  a value, and construction only by the owning package (E01, E02).
- Accessibility rules reject a pointer that outlives its object (E06).
  There is no way to end a lease early here: it ends with its scope.
- Generics are generative, even over run-time values, so two discovered
  devices get different types (E17). Only Rust and C++ also passed that.
- `Has_Access_Values`, a GNAT attribute, looks through nested records (E14).
- Static expression functions pass E15, though without loops: each pair
  is written out, as in Odin.

It loses the rows that need ownership. A limited value can't be copied,
but it can't be moved either, so nothing stops its use after handing it on
(E03, E08). E16 has no compile-time answer, and E07 none. Those four are
what SPARK would have to win back.

Getting E18 was harder than the row shows:

- `pragma Restrictions (No_Dependence => System)` looks ideal, and the
  **binder then refuses to link** the driver with the model, because it's
  partition-wide and the model needs `System`.
- `Restriction_Warnings` links, but `No_Dependence` as a warning **does
  nothing**, so `System.Machine_Code` (inline assembly) got through.
- `driver.adc` now mixes hard bans with warnings made errors by `-gnatwe`,
  plus a hard ban on `pragma Warnings`, which would silence them.
  `ada/attacks.sh` tries 12 ways round it. 11 are blocked, and it links.
- **The twelfth is open.** Any file may declare `package Model.Evil`,
  and a child unit sees `Model`'s private part, so it can forge any
  capability (compiled and confirmed). Configuration can't stop this, since
  `No_Dependence` has no wildcards. It needs a build rule rejecting driver
  units under `Model`.

So Ada's boundary is a blocklist plus a build rule, where Rust's is one
line that forbids a single keyword. I found two holes in my own list in
one pass, and can't claim there are no more.

The probe doesn't exercise representation clauses, which describe a
register to the bit and may be Ada's best feature for this project, so
that strength is unmeasured. Its model is the longest, at 175 lines over 11
files, against Rust's 173 in one.

**Odin** scores the same nine as Zig, row for row, and for the same
reason: no ownership, and no way to keep a value from being made. Every
Odin type has a usable zero value. `@(private)` hides a type's name, but
`b: type_of(a)` still makes one, and struct fields can't be private at
all. It is slightly behind Zig at compile time and ahead on simplicity:

- E15 passes without loops. Compile-time procedure calls don't exist, so
  each pair of windows is a written-out `#assert`, O(n²) lines that only a
  generator would write.
- E14 passes through a neat side door: a `bit_field` may hold only
  scalars, so `send` accepts only those. No reflection is needed, but
  messages must then be bit fields, and `type_field_type` can't walk a
  struct's fields without their names.
- `where` clauses made E10 and E11 one line each, and its model is the
  shortest of the six (92 lines).

It would suit writing drivers against a model, and it can't hold the
model up by itself.

**C++26** does more than its reputation suggests: reflection handled E14,
and a lambda in a default argument gave E17's unique brand, which Swift
and Zig couldn't do. A moved-from object stays nameable, though, and that
loses every row about ownership.

## Traps found in Rust

All are recorded because they would have shipped quietly.

- **E07's pass is a trick, not a feature.** `Drop` holds a `const { panic!() }`
  that fails when drop glue is instantiated. Measured: it catches plain
  drops, scope ends and drops on one branch only, at opt-levels 0 and 3.
  But `mem::forget` walks past it, and under `panic=unwind` it rejects
  *correct* code, since any call before the retire gets a drop on its
  unwind path. Later testing found worse under `panic=abort`: assigning a
  Loan to a table slot is rejected, and so is draining a table and retiring
  every entry, which is correct. **The design dropped the trick** (04). A
  lost Loan is a leak, and the kernel's loan record is what protects memory.
- **E09 passed with a hole in the model.** `fill` was on every `Buffer`
  state, so writing to a `Buffer<Clean>` compiled. The case didn't try it.
  Fixed in the design (04, S01). The probe is left as it was run, and shows
  what a passing row is worth: it tests the mistake it names.
- **`forbid(unsafe_code)` doesn't reach into macros from other crates.** A
  dependency's macro can expand to an `unsafe impl` in a `forbid` crate with
  no complaint. That is useful, and it means such a macro is trusted code.
- **A discarded `const { assert!() }` vanishes.** At opt-level 3 across a
  crate boundary the check silently didn't run, and it did run at 0 and
  1. With the block's value used, it fires at every level. Registers
  are exactly this cross-crate generic case, so the rule is: always use
  the value, and run compile-fail tests at the release opt level.

## Evidence from the sibling projects

C, C++, Swift and Rust have already been used in kernels here. Zig and
Odin have not, so there is no evidence at scale for those two.

| Language | Project | What it showed |
|---|---|---|
| C23 | NeoVectra, 12k lines of kernel | Small, and enforces nothing the model needs |
| C++23 | KaOS, 14k lines | Typed interfaces, with the ownership gaps above |
| Embedded Swift | VectraOS, 39k lines of kernel, plus 8k of C and assembly | Runs on this board. Costs recorded in its own notes: `~Copyable` values can't go in an `Array` (D65), a failed `guard` can end their lifetime early, and a `throws(E)` closure miscompiles through `rethrows` |
| Rust | AbyssBSD-Rust, 110k lines in `sys` and `drivers` | Runs on this board. Its 10k lines of drivers contain no `unsafe`: all 20 textual mentions are the `forbid(unsafe_code)` lines. `kernel`, `sys` and `arch` mention it 1,133 times |

That last row shows the split the model wants at the scale that counts:
a small audited core, and drivers with no `unsafe` at all. One caveat:
AbyssBSD-Rust is monolithic, so this says nothing yet about Rust across
IPC boundaries.

## Recommendation

Use **Rust** for the kernel, drivers and servers:

- stable and pinned, `core` only in the kernel, no third-party crates
  (AbyssBSD's ADR-0002 works);
- `#![forbid(unsafe_code)]` in every driver and server crate;
- `panic=abort`, and no safety property resting on `Drop` (04), which makes
  `mem::forget` a leak and not a hazard, so it needs no ban;
- compile-fail tests in CI at the release opt level. `experiments/enforce`
  is the start of that suite.

Instance types, registers and graph checks should be **generated** from
the machine description by a host tool, not written by hand. Rust's
const generics take integers well but not structured values, and the
description needs a checker that sees the whole graph anyway. So the
"language" is really two: a small description language for the machine,
and Rust for what runs on it. That tool now exists (06).

## What this doesn't show

- **SPARK's prover wasn't run.** Everything above is GNAT, the compiler.
  From memory of SPARK, **not measured**: `gnatprove` adds ownership for
  access types, which could turn E03 and E08, leak checks that may do the
  same for E07, and data-race analysis under Ravenscar for E16. If so, it
  could reach all 18, and prove things no type system here can. The
  price is writing to a subset, with pointers for ownership, and annotating
  for proof. It has been used for a separation kernel (Muen).
- **Linear-type languages** (Austral, ATS) would pass E07 for real, but
  neither is mature enough for this. Unmeasured.
- **One author wrote all six models**, and is better at some idioms than
  others. An ✗ means "not found", not "impossible". Corrections are
  welcome, and a better idiom only has to make its row pass.
- **Toy scale.** 18 small programs say nothing about compile times,
  ergonomics at 100k lines, or how a generator's output reads.
- **Lints weren't counted.** `clang-tidy`'s use-after-move check might
  catch E03 and E08 in C++ (not run: it lacks GCC's reflection).
- **Swift's actors weren't tested.** They are the closest thing in any of
  these languages to the model's sealed objects, and whether they work
  without a runtime in Embedded mode is worth a look.

## What would change this

- **`gnatprove` closing E03, E07, E08 and E16** on this same model, at a
  bearable cost in writing it. Ada would then match Rust's row, with
  better registers, proof, and a real answer to E07, which Rust only
  has by a trick. That is the one result likely to reverse this. The child
  unit hole and the blocklist would still need answers.
- Embedded Swift gaining a module-level `unsafe` ban, stable lifetimes and
  compile-time evaluation. Most of the gap would then be gone, and
  VectraOS's experience on this board would count for a lot.
