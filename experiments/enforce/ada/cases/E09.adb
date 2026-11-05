with Model; use Model;
with Dpu4;
procedure Case_Body (D : Dpu4.Dpu; C : Buffer_Cached) is
   L : constant Dpu4.Lease := Dpu4.Power (D);
   Ln : constant Dpu4.Loan := Dpu4.Scanout (L, C); -- @bad
   Ln : constant Dpu4.Loan := Dpu4.Scanout (L, Clean (C)); -- @ok
begin
   Fill (Dpu4.Retire (Ln), 1);
end Case_Body;
