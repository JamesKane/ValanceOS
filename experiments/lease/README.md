# Lease check

Do revocation and domain teardown keep their promises? `docs/04-rust-design.md`
has the properties, and `docs/05-other-boards.md` the results and limits.

    bash run-all.sh                            # all seven at once, 8 minutes, 2 GB each
    cargo run --release --bin check NoTlbWait  # one flaw
    cargo run --release --bin check k3         # one scenario, with its flaws
    NO_DMA=1 cargo run --release --bin check StreamIgnoresSmmu

    cargo run --release --bin check-domains    # budgets, spawn and kill: seconds
    cargo run --release --bin check-ipc        # capabilities in calls, the wait: a minute
    cargo run --release --bin check-link       # a Link's sleep handshake: instant

`src/domains.rs`, checked by `check-domains`, is a second module of the same kind: domains made at run
time, what they spend, and how they end. `domain-results.txt` is its last run.

`src/ipc.rs`, checked by `check-ipc`, is a third: calls that carry capabilities,
racing with death and full tables, and the WaitSet. `ipc-results.txt` is its last
run. `check-link` is different: it explores a model of `qos::Link`'s handshake, one
step per load or store, with store buffers, because a race lives between
instructions. `link-results.txt` is its last run.

`src/lib.rs` is written as kernel code: `no_std`, no allocation,
`forbid(unsafe_code)`, hardware behind `Hal`. `src/bin/check.rs` explores
every state of a small machine, in seven shapes, in which everything
except the kernel is an adversary. `results.txt` is the last run.

Each `Flaw` removes one safeguard, and the checker must catch it, with a
trace. A flaw that isn't caught means a property is missing, the safeguard does
nothing, or the checker can't see it: the same state count as the baseline is
the sign. All three have happened here, so read the traces too.

**Never let the environment ask the kernel for what it is testing.** That has
hidden three flaws, and writing the rule down didn't stop the third. Keep a
separate ledger, and change it only on what the world did.

The `NO_DMA` command exists because a property that has never fired might be
vacuous: without DMA, that flaw has to show up as the kernel's own touch of an
unpowered SMMU. The run also reports any action that never fired, since a check
that never reaches an action says nothing about it.
