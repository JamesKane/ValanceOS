#!/usr/bin/env bash
# Every scenario at once, each with its flaws, into results.txt. Fails if any
# baseline is violated or any flaw isn't caught.
set -u
cd "$(dirname "$(realpath "$0")")"
cargo build --release -q || exit 1
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
all="sky1 q8b-gpu q8b-mdss-dsp k3 sky1-pool q8b-pool k3-pool"
for s in $all; do (./target/release/check "$s"; echo $? > "$T/$s.rc") > "$T/$s.out" 2>&1 & done
wait
rc=0
for s in $all; do cat "$T/$s.out"; [ "$(cat "$T/$s.rc")" = 0 ] || rc=1; done > results.txt
for s in $all; do [ "$(cat "$T/$s.rc")" = 0 ] || rc=1; done
exit $rc
