# API shape

The design's Rust API, compiled and attacked. `docs/04-rust-design.md` is the
argument.

    python3 run.py      # builds for aarch64 and riscv64, runs the sim, then the cases
    bash attacks.sh     # ways round it from a forbid crate, and the hot path
    python3 audit.py    # safe functions that take a number and reach memory

| File | Is |
|---|---|
| `qos.rs` | the trusted runtime, with `unsafe` |
| `drv_dpu.rs` | a display driver, `forbid(unsafe_code)` |
| `drv_vpu.rs` | one VPU driver for Sky1 and K3, naming neither |
| `srv_power.rs` | the supply server's GPU bring-up, `forbid(unsafe_code)` |
| `sim_hw.rs`, `sim_main.rs` | a fake kernel, to run the driver on the host |
| `sim_kernel.rs`, `sim_session.rs` | the fake kernel's Endpoints, WaitSets and domain death, and a real session on real threads |
| `cases/` | `// @bad` and `// @ok` variants, as in `experiments/enforce`: S from Sky1, B from the other boards, C for run-time creation, I for calls, the wait and Links |

The `classes`, `sky1`, `q8b` and `k3` crates aren't here: `build.sh` generates
them with `machc` from `../../machine`.

Needs `rustc` with `aarch64-unknown-none` and `rust-src`, `clang`, and
`llvm-objdump`. RISC-V's `core` is built from `rust-src`, so no target needs
installing. Register offsets are illustrative. Read the error text in `results.tsv`, because the
runner checks only that compilation failed.
