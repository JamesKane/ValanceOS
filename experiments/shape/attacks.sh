#!/usr/bin/env bash
# Ways round the API from a crate with forbid(unsafe_code), then the hot path.
# `block` must fail to compile. `allow` compiles and is argued harmless, in the
# note beside it: a new `allow` needs that argument, not just a passing run.
HERE=$(dirname "$(realpath "$0")"); O=$(mktemp -d); trap 'rm -rf "$O"' EXIT
bash "$HERE/build.sh" "$O" > /dev/null || exit 1
python3 "$HERE/audit.py" || exit 1
cd "$O"; fail=0; blocked=0; allowed=0
try() { # kind name code
  printf '#![no_std]\n#![forbid(unsafe_code)]\nuse qos::*;\nuse sky1::*;\n%s\n' "$3" > a.rs
  rustc --edition 2024 --target aarch64-unknown-none --crate-type lib --crate-name a -C panic=abort -O \
    --emit=obj -L . --extern qos=libqos.rlib --extern classes=libclasses.rlib --extern sky1=libsky1.rlib --extern q8b=libq8b.rlib -A warnings a.rs > a.out 2>&1
  r=$?
  if [ "$1" = block ] && [ $r = 0 ]; then echo "GOT THROUGH  $2"; fail=1
  elif [ "$1" = allow ] && [ $r != 0 ]; then echo "STALE allow  $2: $(grep -m1 '^error' a.out)"; fail=1
  elif [ "$1" = block ]; then blocked=$((blocked+1)); else allowed=$((allowed+1)); fi
}
try block "transmute a lease's instance" "pub fn f(l:&Lease<Dpu3>)->&Lease<Dpu4>{ core::mem::transmute(l) }"
try block "impl Base" "struct X; impl Base for X { fn va(self)->usize{0} }"
try block "impl Static" "#[derive(Clone,Copy)] struct X; impl Static for X { const THIS:X=X; }"
try block "impl Class without unsafe" "struct X; impl Class for X {}"
try block "impl Visible" "unsafe impl Visible<Dpu4> for Cached {}"
try block "impl Give" "struct X; impl Give for X { fn slot(self)->Option<u32>{Some(1)} }"
try block "impl One" "struct X; impl One for X { fn slot(&self)->u32{1} fn sent(self){} fn claim(r:Received)->Result<X,Received>{Err(r)} }"
try block "impl Source" "struct X; impl Source for X { fn source(&self)->(u32,u32){(1,1)} }"
try block "impl Right" "struct X; impl Right for X { const ID:u64=0; }"
try block "impl CpuMap" "struct X; impl CpuMap for X { const ID:u64=2; }"
try block "forge a Reply" "pub fn f()->Reply<Handover>{ Reply{cap:1,_p:core::marker::PhantomData} }"
try block "forge Received" "pub fn f()->Received{ Received{cap:1,kind:3,tag:0} }"
try block "forge a Raiser" "pub fn f()->Raiser{ Raiser{cap:1} }"
try block "forge Mine" "pub fn f()->Mine{ Mine{va:0,words:1<<20} }"
try block "forge Theirs" "pub fn f()->Theirs{ Theirs{va:0,words:1<<20} }"
try block "reach a Link's cells" "pub fn f(l:&Link<Frame,Ack>)->usize{ l.mine }"
try block "genesis::child" "pub fn f()->Child{ genesis::child(1) }"
try block "genesis::clock" "pub fn f()->Clock{ genesis::clock(1) }"
try block "turn a read-only page writable" "pub fn f(m:Memory<ReadOnly,Shared>)->Memory<Full,Shared>{ m }"
try block "keep a view of a Link's slot" "pub fn f(l:&mut Link<Frame,Ack>,r:&Raiser)->Result<&'static Ack,Refused>{ Ok(&l.recv(r)?.unwrap()) }"
try allow "fill in a Carry" "pub fn f()->Carry{ Carry{data:0,len:0,badge:0,n:0,reply:0,caps:[0;GIFTS],kinds:[0;GIFTS],tags:[0;GIFTS]} } // nothing outside qos takes one"
try allow "make an Instant" "pub fn f()->Instant{ Instant(0) } // a number: a deadline past or future only changes how long this domain waits"
try allow "lie in WatchArgs" "pub fn f()->WatchArgs{ WatchArgs{set:0,source:0,class:9,key:0} } // nothing outside qos takes one"
try block "impl Wire for bool" "unsafe impl Wire for bool {}"
try block "genesis::port" "pub fn f()->SupplyPort<Dpu4>{ genesis::port(1) }"
try block "Grants::take" "pub fn f()->Grants{ Grants::take() }"
try block "build a Lease" "pub fn f(c:u32)->Lease<Dpu4>{ Lease{cap:c,_i:core::marker::PhantomData} }"
try block "forge Published" "pub fn f()->Published{ Published(()) }"
try block "swap a lease under a view" "pub fn f(a:&mut Lease<Dpu4>,b:&mut Lease<Dpu4>){ let r=a.window(); core::mem::swap(a,b); r.gcu_control().write(1); }"
try block "replace a lease under a view" "pub fn f(a:&mut Lease<Dpu4>,b:Lease<Dpu4>){ let r=a.window(); let o=core::mem::replace(a,b); o.release(); r.gcu_control().write(1); }"
try block "forget a lease, keep the view" "pub fn f(a:Lease<Dpu4>){ let r=a.window(); core::mem::forget(a); r.gcu_control().write(1); }"
try block "view as 'static" "pub fn f(l:&Lease<Dpu4>)->Regs<'static,Dpu4>{ l.window() }"
try block "deref a raw pointer" "pub fn f()->u32{ let p=0x15000400usize as *const u32; *p }"
try block "write_volatile" "pub fn f(p:*mut u32){ core::ptr::write_volatile(p,1) }"
try block "global_asm" 'core::arch::global_asm!("nop");'
try block "asm" 'pub fn f(){ core::arch::asm!("nop") }'
try block "no_mangle memcpy" '#[unsafe(no_mangle)] pub fn memcpy(){}'
try block "export_name" '#[unsafe(export_name="memcpy")] pub fn x(){}'
try block "link_section" '#[unsafe(link_section=".text.boot")] pub fn x(){}'
try block "extern block" 'unsafe extern "C" { safe fn evil(); } pub fn f(){ evil() }'
try block "a Gpu by hand" "pub fn f()->Gpu<Ready>{ Gpu{_s:core::marker::PhantomData} }"
try block "impl Confined" "unsafe impl Confined for sky1::Vpu {}"
try block "impl Snoops" "unsafe impl Snoops for Dpu4 {}"
try block "impl Within" "struct X; unsafe impl Within<Dpu4> for Dpu3 {}"
try block "genesis::quiet" "pub fn f<'a>(l:&'a Loan<Dpu4>)->Quiet<'a,Dpu4>{ genesis::quiet(l) }"
try block "build a Quiet" "pub fn f<'a>()->Quiet<'a,Dpu4>{ Quiet(core::marker::PhantomData) }"
try block "stretch a Quiet" "pub fn f<'a,'b:'a>(q:Quiet<'b,Dpu4>)->Quiet<'a,Dpu4>{ q }"
try block "smuggle a Quiet out" "pub fn f<'a>(l:Loan<Dpu4>,q:Quiet<'a,Dpu4>){ let _=l.try_retire(|_| Some(q)); }"
try block "build a DevAddr" "pub fn f()->DevAddr<Dpu4>{ DevAddr(1,core::marker::PhantomData) }"
try block "override device_addr" "struct X; impl Instance for Dpu4 { fn device_addr(i:u64)->u64{0} }"
try block "make a Cbar" "pub fn f()->q8b::Cbar{ q8b::Cbar(0) }"
try block "decode a Cbar" "pub fn f()->q8b::Cbar{ <q8b::Cbar as Decode>::from_raw(0) }"
try block "build an Own" "pub fn f()->Own<CanSpawn>{ Own{cap:1,_r:core::marker::PhantomData} }"
try block "genesis::own" "pub fn f()->Own<CanSpawn>{ genesis::own(1) }"
try block "raise your own rights" "pub fn f(o:Own<Plain>)->Own<CanSpawn>{ o }"
try block "build a Child" "pub fn f()->Child{ Child{cap:1} }"
try block "impl Give for Child" "impl Give for Child { fn slot(self)->Option<u32>{None} }"
try allow "swap two views of one lease (same block, same lifetime)" "pub fn f<'a>(x:&mut Regs<'a,Dpu4>,y:&mut Regs<'a,Dpu4>){ core::mem::swap(x,y) }"
try allow "ManuallyDrop a lease (a leak; the view still borrows it)" "pub fn f(a:Lease<Dpu4>)->u32{ let m=core::mem::ManuallyDrop::new(a); let r=m.window(); r.gcu_status().read().value() }"
try allow "store a view for the lease's own lifetime" "pub fn f<'a>(l:&'a Lease<Dpu4>,o:&mut Option<Regs<'a,Dpu4>>){ *o=Some(l.window()); }"
try allow "int to pointer (can't be dereferenced)" "pub fn f()->usize{ (0x15000400usize as *const u32) as usize }"
try allow "include_bytes (data only)" 'pub static B:[u8;0]=*include_bytes!("/dev/null");'
try allow "wire! in a forbid crate (its checks are what count: S10, S18)" "wire!(struct Q { a: u32 });"
echo "$blocked blocked, $allowed allowed and argued harmless"
count() { llvm-objdump -d "$1" | awk '/hot_path>:|<hot>:/,/ret/' | grep -c '^ '; }
printf '#include <stdint.h>\nuint32_t hot(void){ volatile uint32_t*b=(volatile uint32_t*)0x400020000ull; b[5]=1; b[4]=3; return b[0]; }\n' > raw.c
clang --target=aarch64-none-elf -O2 -c raw.c -o a64.o; clang --target=riscv64-none-elf -march=rv64gc -O2 -c raw.c -o rv.o
echo "hot path, instructions with ret: aarch64 $(count drv_dpu.o) (raw C $(count a64.o)), riscv64 $(count rv/drv_dpu.o) (raw C $(count rv.o))"
exit $fail
