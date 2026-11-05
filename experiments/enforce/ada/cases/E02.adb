with Model; use Model;
with Dpu4;
procedure Case_Body (S : Dpu4.Stream; D : Dpu4.Dpu) is
   Copy : Dpu4.Stream := S; -- @bad
begin
   Dpu4.Bind (D, S);
end Case_Body;
