#!/usr/bin/env bash
# Builds every crate for aarch64 and riscv64, then runs the driver on a fake
# kernel. RISC-V's core is built from rust-src: no target needs installing.
set -eu
HERE=$(dirname "$(realpath "$0")"); OUT=${1:-$HERE/out}; mkdir -p "$OUT"; cd "$OUT"
# The machine crates aren't in this directory: machc writes them from
# ../../machine, and fails the build if a check fails.
ROOT=$HERE/../..
rustc --edition 2024 -O -o machc "$ROOT/tools/machc/machc.rs"
./machc "$ROOT/machine" "$OUT/gen"
GEN=$OUT/gen
CHECK="--check-cfg cfg(sim)"
RV=riscv64gc-unknown-none-elf
sysroot() {
  [ -d rvsys ] && return
  mkdir -p rvb/src rvsys/lib/rustlib/$RV/lib
  printf '[package]\nname="b"\nversion="0.0.0"\nedition="2024"\n[lib]\npath="src/lib.rs"\n' > rvb/Cargo.toml
  echo '#![no_std]' > rvb/src/lib.rs
  (cd rvb && RUSTC_BOOTSTRAP=1 cargo build -q --offline --release -Zbuild-std=core --target $RV)
  cp rvb/target/$RV/release/deps/*.rlib rvsys/lib/rustlib/$RV/lib/
}
all() { # dir, rustc args...
  local d=$1; shift; mkdir -p "$d"
  local ex="--extern qos=libqos.rlib --extern classes=libclasses.rlib"
  (cd "$d"
   rustc "$@" --crate-type rlib --crate-name qos "$HERE/qos.rs"
   rustc "$@" --crate-type rlib --crate-name classes --extern qos=libqos.rlib "$GEN/classes.rs"
   for c in sky1 q8b k3; do rustc "$@" --crate-type rlib --crate-name $c $ex "$GEN/$c.rs"; done
   rustc "$@" --crate-type rlib --crate-name drv_dpu $ex --extern sky1=libsky1.rlib --emit=link,obj "$HERE/drv_dpu.rs"
   rustc "$@" --crate-type rlib --crate-name drv_vpu $ex "$HERE/drv_vpu.rs"
   rustc "$@" --crate-type rlib --crate-name srv_power $ex --extern sky1=libsky1.rlib "$HERE/srv_power.rs")
}
all . --edition 2024 -C panic=abort -O $CHECK -L . --target aarch64-unknown-none
sysroot
all rv --edition 2024 -C panic=abort -O $CHECK -L . --target $RV --sysroot "$OUT/rvsys"
all sim --edition 2024 -C panic=abort --cfg sim $CHECK -L .
cd sim
rustc --edition 2024 -C panic=abort --cfg sim $CHECK -L . --crate-name sim_main --extern qos=libqos.rlib --extern classes=libclasses.rlib \
  --extern sky1=libsky1.rlib --extern k3=libk3.rlib --extern drv_dpu=libdrv_dpu.rlib --extern drv_vpu=libdrv_vpu.rlib --extern srv_power=libsrv_power.rlib "$HERE/sim_main.rs"
./sim_main
rustc --edition 2024 -C panic=abort -O --cfg sim $CHECK -L . --crate-name sim_session --extern qos=libqos.rlib "$HERE/sim_session.rs"
./sim_session
