with Model; use Model;
with Model.Nvme_Unit;
procedure Case_Body (Base_A, Base_B : U64) is
   package A is new Model.Nvme_Unit (Base_A);
   package B is new Model.Nvme_Unit (Base_B);
   Qa : constant A.Queue := A.Open;
   Qb : constant B.Queue := B.Open;
begin
   A.Ring (Qa);
   B.Ring (Qb);
   A.Ring (Qb); -- @bad
end Case_Body;
