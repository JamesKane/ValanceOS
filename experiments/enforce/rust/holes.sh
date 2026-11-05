#!/usr/bin/env bash
# Two things the probe's Rust model got wrong, found later. See docs/03 and 04.
# Prints what compiles against model.rs, at opt-levels 0 and 3.
HERE=$(dirname "$(realpath "$0")"); D=$(mktemp -d); trap 'rm -rf "$D"' EXIT; cd "$D"
R="rustc --edition 2024 --target aarch64-unknown-none -C panic=abort"
$R -O --crate-type rlib --crate-name model "$HERE/model.rs" -o libmodel.rlib || exit 1
try() { printf '#![no_std]\n#![forbid(unsafe_code)]\nuse model::*;\npub struct F { s: [Option<Loan<4>>; 3] }\n%s\n' "$2" > c.rs
  for o in 0 3; do
    $R -C opt-level=$o --crate-type lib --crate-name c --emit=obj -L . --extern model=libmodel.rlib -A warnings c.rs > c.out 2>&1
    printf '%-44s O%s %s\n' "$1" $o "$([ $? = 0 ] && echo compiles || echo rejected)"
  done; }
try "E09 hole: write after clean (bad, compiles)" 'pub fn p(mut g: Grants) { let l = g.dpu4.power(); let mut b = g.buf.clean(); b.fill(1); let _ = l.scanout(b).retire(); }'
try "store: assign into a slot"     'pub fn p(f:&mut F,l:Loan<4>){ f.s[0]=Some(l); }'
try "store: replace, retire the old" 'pub fn p(f:&mut F,l:Loan<4>){ if let Some(o)=f.s[0].replace(l){ let _=o.retire(); } }'
try "store: insert if empty"        'pub fn p(f:&mut F,l:Loan<4>){ if f.s[0].is_none(){ f.s[0].insert(l); } }'
try "store: drain and retire all (correct code)" 'pub fn p(mut f:F){ for s in &mut f.s { if let Some(o)=s.take(){ let _=o.retire(); } } }'
try "store: drop the table (the mistake)" 'pub fn p(f:F){ }'
