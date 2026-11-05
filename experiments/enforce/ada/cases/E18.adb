with Model; use Model;
with System.Storage_Elements; -- @bad
procedure Case_Body (R : Rcsu) is
   V : U32 with Volatile, Address => System.Storage_Elements.To_Address (16#1500_0218#); -- @bad
begin
   Write (Pgctrl (R), 1); -- @ok
   V := 1; -- @bad
end Case_Body;
