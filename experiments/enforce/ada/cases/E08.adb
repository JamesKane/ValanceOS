with Model; use Model;
with Dpu4;
procedure Case_Body (D : Dpu4.Dpu; C : Buffer_Cached) is
   L : constant Dpu4.Lease := Dpu4.Power (D);
   B : constant Buffer_Clean := Clean (C);
   Ln : constant Dpu4.Loan := Dpu4.Scanout (L, B);
begin
   Fill (B, 2); -- @bad
   Fill (Dpu4.Retire (Ln), 3);
end Case_Body;
