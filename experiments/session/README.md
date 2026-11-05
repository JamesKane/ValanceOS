# Session check

Do two honest `vcore` sessions ever close on each other, lose a call, or lose
events without saying so? This runs the shipped code in `lib/vcore/src/session`,
compiled with its flaws available, against a world that does everything it's
allowed to, in any order.

    cargo run --release -p session-check          # 20 seconds, 0.7 GB
    cargo run --release -p session-check wide     # one shape, baseline only
    BUDGET_MB=20000 cargo run --release -p session-check full

`results.txt` is the last run. A flaw has to be caught in some shape, with a
trace. "Unseen" in one shape is fine, and usually means that shape can't reach
it, but read which property caught it: `ReuseIds` shows as a closed session in
`deep`, and only `wide` and `quota` show the ID itself reused.

## Shapes

One shape with every budget at once doesn't finish. Each of these is exhaustive
for its own budgets, and they are not the product of them.

| Shape | Objects | Calls | Events | States | Fails | Service quota | For |
|---|---|---|---|---|---|---|---|
| `deep` | 1 | 2 | 3 | 2 | 1 | 2 | overflow, coalescing, replies |
| `wide` | 2 | 1 | 1 | 1 | 1 | 2 | races between objects |
| `quota` | 2 | 1 | 1 | 0 | 0 | 1 | `refuse`, which the others can't reach |
| `full` | 2 | 2 | 3 | 2 | 1 | 2 | by name only |

**Measured, 2026-11-05:** `full` hadn't finished at 20.75 million states and 20 GB,
with 1.3 million queued, so nothing is claimed for it. No run has shown that
a bug needing two objects *and* deep queues doesn't exist.

## Memory

The first version of this checker reached 42 GB in two minutes, and the kernel
killed it with nothing reported. Three things changed, and the first two matter
to anyone adding to it:

- **The key is `Session::canon`, not the whole struct.** Slot numbers, free-list
  order, a free slot's old contents and `rx` after its message was handled can't
  change what happens next, but each of them split one state into many. Anything
  new in `Session` that behaviour depends on has to go in `canon`.
- **The ring is a ring.** It was an out queue, a move action and an unbounded in
  queue. That was more states, and a peer that stopped reading never stopped the
  writer, so CDS 6.15's case wasn't really there. Now each direction has `CAP`
  cells in all.
- **There's a budget.** Over `BUDGET_MB` (4000) of resident memory a run stops
  and reports INCOMPLETE, which fails the run. Time limits don't protect the
  machine: `timeout 250` didn't.

## The audit

Merging states can hide bugs, so `canon` isn't trusted. Whenever a state's key has
been seen, its future is compared with the first state to have that key: the same
verdict from `settle`, and the same key after every action. Up to 200,000 states
per shape are kept whole for this, which covers all of `deep`, `wide` and `quota`.

`CanonForgetsReset` leaves `reset_due` out of the key and changes no behaviour, so
only the audit can catch it. If it stops being caught, the audit has stopped working.

Limits: the audit tests pairs that were reached. Peers here are honest, `CAP` is 1
and messages are one cell. `lib/vcore/tests/session.rs` takes what that leaves out:
messages over several cells, a hostile peer's bytes, what allocates, and sessions
on the fake kernel. That's examples, not exhaustion. Reordering inside a ring,
and sleeping for room for a whole message, are `experiments/lease`'s `check-link`.
