#!/usr/bin/env bash
# Does the model cost anything? Builds one GPU bring-up per language for
# aarch64 at full optimisation and prints the instructions of `bringup`.
set -u
HERE=$(dirname "$(dirname "$(realpath "${BASH_SOURCE[0]}")")")
T=$(mktemp -d); cd "$T"
SW=$HOME/.local/share/swiftly/toolchains/6.4.1/usr/bin
DIS="$SW/llvm-objdump"; [ -x "$DIS" ] || DIS=llvm-objdump
show() { echo "== $1"; "$DIS" -d --no-show-raw-insn --disassemble-symbols="$2" "$3" 2>&1 | grep -E '^\s+[0-9a-f]+:' | sed 's/^ *[0-9a-f]*: *//' ; echo "instructions: $("$DIS" -d --no-show-raw-insn --disassemble-symbols="$2" "$3" | grep -cE '^\s+[0-9a-f]+:')"; }

# Raw C: what a hand-written driver would emit, as the baseline.
cat > raw.c <<'E'
unsigned bringup(void) {
    volatile unsigned *pg = (unsigned *)0x15000218;
    *pg = *pg | 1;
    return *(volatile unsigned *)0x15010000;
}
E
"$SW/clang" --target=aarch64-none-elf -ffreestanding -O2 -c raw.c -o raw.o && show "C, raw pointers" bringup raw.o

cp "$HERE/rust/model.rs" model.rs
cat >> model.rs <<'E'
pub fn boot() -> Grants { Grants { gpu: gpu(), rcsu: Rcsu { _p: () }, mbox: Mailbox { _p: () },
    dpu3: Dpu { _p: () }, dpu4: Dpu { _p: () }, stream3: Stream { _p: () }, stream4: Stream { _p: () },
    buf: Buffer { addr: 0x8000_0000, _c: PhantomData }, thread: ThreadCtx { _p: () }, irq: IrqCtx { _p: () }, core1: Core { _p: () } } }
E
rustc --edition 2024 --target aarch64-unknown-none --crate-type rlib --crate-name model -C panic=abort -C opt-level=3 model.rs -o libmodel.rlib 2>/dev/null
cat > b.rs <<'E'
#![no_std]
use model::*;
#[unsafe(no_mangle)] pub extern "C" fn bringup() -> u32 {
    let g = boot();
    g.gpu.domain_on().clocks_on().assert_reset().release_reset().enable_qchannel(&g.rcsu).id()
}
E
rustc --edition 2024 --target aarch64-unknown-none --crate-type lib --crate-name b -C panic=abort -C opt-level=3 --emit=obj -L . --extern model=libmodel.rlib b.rs -o rust.o 2>&1 | grep -E '^error' ; show "Rust" bringup rust.o

sed 's/fileprivate init() {\n        gpu/init() {\n        gpu/' "$HERE/swift/model.swift" > m.swift
python3 - <<'P'
s=open('m.swift').read()
s=s.replace("    fileprivate init() {\n        gpu = Gpu()","    init() {\n        gpu = Gpu()")
open('m.swift','w').write(s)
P
cat > b.swift <<'E'
@_cdecl("bringup") public func bringup() -> UInt32 {
    let g = Grants()
    return g.gpu.domainOn().clocksOn().assertReset().releaseReset().enableQchannel(g.rcsu).id()
}
E
"$SW/swiftc" -target aarch64-none-none-elf -enable-experimental-feature Embedded -enable-experimental-feature Lifetimes -swift-version 6 -strict-memory-safety -wmo -parse-as-library -O -c -module-name Probe m.swift b.swift -o swift.o 2>&1 | grep -E 'error' | head -3; show "Embedded Swift" bringup swift.o

cp "$HERE/zig/model.zig" .
cat > b.zig <<'E'
const m = @import("model.zig");
export fn bringup() u32 {
    const g: m.Grants = .{};
    return g.gpu.domainOn().clocksOn().assertReset().releaseReset().enableQchannel(g.rcsu).id();
}
E
zig build-obj -target aarch64-freestanding-none -O ReleaseFast -fomit-frame-pointer b.zig -femit-bin=zig.o 2>&1 | head -3; show "Zig" bringup zig.o

# C++: GCC has reflection but no aarch64 target here, so clang builds the
# same model with the reflective send() cut out.
python3 - "$HERE/cpp/model.hpp" <<'P'
import re,sys
s=open(sys.argv[1]).read()
s=s.replace('#include <meta>\n','').replace('#include <cstdint>\n','').replace('#include <type_traits>\n','').replace('#include <utility>\n','')
s='''namespace std { using uint32_t=unsigned; using uint64_t=unsigned long; using uintptr_t=unsigned long; using size_t=unsigned long;
template<class A,class B> constexpr bool is_same_v=__is_same(A,B);
template<class T> struct rr{using type=T;}; template<class T> struct rr<T&>{using type=T;}; template<class T> struct rr<T&&>{using type=T;};
template<class T> constexpr typename rr<T>::type&& move(T&& t){return static_cast<typename rr<T>::type&&>(t);} }
'''+s
s=re.sub(r'template <class T> consteval bool is_wire\(\) \{.*?^template <class M> void send.*?\n','',s,flags=re.S|re.M)
open('model.hpp','w').write(s)
P
cat > b.cpp <<'E'
#include "model.hpp"
using namespace model;
extern "C" u32 bringup() {
    Grants g = Boot::grants();
    return std::move(g.gpu).domain_on().clocks_on().assert_reset().release_reset().enable_qchannel(g.rcsu).id();
}
E
"$SW/clang++" --target=aarch64-none-elf -std=c++23 -ffreestanding -fno-exceptions -fno-rtti -O2 -c b.cpp -o cpp.o 2>&1 | grep -E 'error' | head -3; show "C++" bringup cpp.o
mkdir -p ob
cat > ob/b.odin <<'E'
package probe_cost
import m "probe:model"
@(export) bringup :: proc "c" () -> u32 {
	g: m.Grants
	return m.gpu_id(m.enable_qchannel(m.release_reset(m.assert_reset(m.clocks_on(m.domain_on(g.gpu)))), g.rcsu))
}
E
"${ODIN:-/opt/odin/odin}" build ob -build-mode:obj -target:freestanding_arm64 -no-entry-point -o:aggressive -collection:probe="$HERE/odin" -out:odin.o 2>&1 | head -3; show "Odin" bringup odin.o
# Ada: GNAT here has no aarch64 target, so this compares with C on x86-64.
xshow() { echo "== $1, x86-64"; objdump -d --no-show-raw-insn --disassemble=bringup "$2" | grep -E '^\s+[0-9a-f]+:' | sed 's/^ *[0-9a-f]*:\s*/\t/'; echo "instructions: $(objdump -d --no-show-raw-insn --disassemble=bringup "$2" | grep -cE '^\s+[0-9a-f]+:')"; }
/usr/bin/gcc -O2 -fno-pic -fcf-protection=none -c raw.c -o rawx.o && xshow "C, raw pointers" rawx.o
# Model.Mmio is Inline, not Inline_Always, because Inline_Always would drag
# its System-using body into driver units under driver.adc. Trusted code
# built for release can have it, so this copy does.
mkdir ada; cp "$HERE"/ada/*.ad? ada/; sed -i 's/with Inline;/with Inline_Always;/' ada/model-mmio.ads
/usr/bin/gcc -O2 -gnat2022 -gnatn2 -gnatp -fno-pic -fcf-protection=none -Iada -c ada/model-cost.adb 2>&1 | head -3; xshow "Ada" model-cost.o
rm -rf "$T"
