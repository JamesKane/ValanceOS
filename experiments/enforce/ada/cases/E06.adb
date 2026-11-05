with Model; use Model;
with Dpu4;
function Case_Body (D : Dpu4.Dpu) return U32 is
   type Keep is access constant Dpu4.Lease; -- @bad
   K : Keep; -- @bad
   V : U32;
begin
   declare
      L : aliased constant Dpu4.Lease := Dpu4.Power (D);
   begin
      V := Dpu4.Status (L'Access); -- @ok
      K := L'Access; -- @bad
   end;
   V := Dpu4.Status (K); -- @bad
   return V;
end Case_Body;
