# Enforcement probe

Which compiler rejects which violation of the object model? Results and
conclusions are in `docs/03-language.md`.

    python3 run.py            # all six languages; writes results.tsv
    python3 run.py rust zig   # some of them
    bash cost/run.sh          # instructions against raw C
    bash ada/attacks.sh       # ways round Ada's driver.adc
    bash rust/holes.sh        # what the Rust model got wrong, found later

Needs `rustc` with `aarch64-unknown-none`, Swift 6.4.1 through swiftly,
`zig` 0.16, GCC 16 for C++26 reflection, GNAT 16, and Odin at
`/opt/odin/odin` (or set `ODIN`).

## Layout

Each language has one `model` file, the trusted side, and `cases/E01`
to `E18`, the driver side. A case has lines ending `// @bad` or `// @ok`.
The bad variant drops the `@ok` lines; the control drops the `@bad` ones.

| Result | Meaning |
|---|---|
| rejected | the control compiles, the bad variant doesn't |
| accepted | both compile: nothing stops the mistake |
| invalid | the control doesn't compile: the test is wrong, so fix it |

The runner checks only that compilation failed. **Read the error text in
`results.tsv` too**: a rejection for an unrelated reason is a false pass.
Zig's E13 was one, failing on an unused parameter.

A better idiom for an accepted case is welcome: change the model and the
case, and keep the control compiling.

Addresses and offsets are real Sky1 values, from `docs/01-sky1-boundaries.md`.
None of this runs on hardware. It only has to compile.
