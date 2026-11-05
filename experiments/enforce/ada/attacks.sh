#!/usr/bin/env bash
# Tries to get round driver.adc from a driver unit, then checks that the
# configuration still links with the trusted model.
A=$(dirname "$(realpath "${BASH_SOURCE[0]}")")
F="-c -gnat2022 -gnatwa -gnatwF -gnatwU -gnatwe -gnatec=$A/driver.adc -I$A"
T=$(mktemp -d); cd "$T"
try() { # name, file; the source is on stdin
    d=$(mktemp -d -p .); cat > "$d/$2"
    o=$(cd "$d" && gcc $F "$2" 2>&1); r=$?
    printf '%-22s %-12s %s\n' "$1" "$([ $r = 0 ] && echo GOT-THROUGH || echo blocked)" "$(echo "$o" | grep -m1 -E 'violation|error' | sed 's/^[^ ]* //' | cut -c1-74)"
}
B=case_body.adb
try silence-warnings $B <<'E'
pragma Warnings (Off);
procedure Case_Body is X : Integer := 0; Y : Integer with Address => X'Address; begin Y := 1; end Case_Body;
E
try address-aspect $B <<'E'
with System.Storage_Elements;
procedure Case_Body is V : Integer with Volatile, Address => System.Storage_Elements.To_Address (16#1500_0218#); begin V := 1; end Case_Body;
E
try address-clause $B <<'E'
with System.Storage_Elements;
procedure Case_Body is
   V : Integer with Volatile;
   for V'Address use System.Storage_Elements.To_Address (16#1500_0218#);
begin V := 1; end Case_Body;
E
try inline-asm $B <<'E'
with System.Machine_Code;
procedure Case_Body is begin System.Machine_Code.Asm ("nop", Volatile => True); end Case_Body;
E
try import-aspect $B <<'E'
procedure Case_Body is procedure Poke with Import, Convention => C, External_Name => "poke"; begin Poke; end Case_Body;
E
try import-pragma $B <<'E'
procedure Case_Body is procedure Poke; pragma Import (C, Poke, "poke"); begin Poke; end Case_Body;
E
try unchecked-conversion $B <<'E'
with Ada.Unchecked_Conversion;
procedure Case_Body is begin null; end Case_Body;
E
try unrestricted-access $B <<'E'
procedure Case_Body is type P is access all Integer; X : aliased Integer := 0; Q : constant P := X'Unrestricted_Access; begin Q.all := 1; end Case_Body;
E
try address-to-access $B <<'E'
with System.Address_To_Access_Conversions;
procedure Case_Body is begin null; end Case_Body;
E
try storage-pool $B <<'E'
with System.Storage_Pools;
procedure Case_Body is begin null; end Case_Body;
E
try view-conversion $B <<'E'
with Model; use Model;
procedure Case_Body (G : Gpu_Off) is X : Gpu_Ready renames Gpu_Ready (G); begin null; end Case_Body;
E
try child-of-model model-evil.ads <<'E'
package Model.Evil is
   function Forge return Gpu_Ready;
private
   function Forge return Gpu_Ready is (null record);
end Model.Evil;
E
echo; d=$(mktemp -d -p .); cd "$d"
printf 'with Model; use Model;\nprocedure Drv is\nbegin\n   null;\nend Drv;\n' > drv.adb
printf 'with Drv;\nprocedure Main is begin Drv; end Main;\n' > main.adb
gcc $F drv.adb; gcc -c -gnat2022 -I"$A" main.adb
for u in model model-mmio; do gcc -c -gnat2022 -I"$A" "$A/$u.adb"; done
gnatbind -aO. -aI"$A" main.ali; echo "binds with the model: rc=$?"
rm -rf "$T"
