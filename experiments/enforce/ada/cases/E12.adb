with Dpu3;
with Dpu4;
procedure Case_Body (D : Dpu4.Dpu; S3 : Dpu3.Stream; S4 : Dpu4.Stream) is
begin
   Dpu4.Bind (D, S4); -- @ok
   Dpu4.Bind (D, S3); -- @bad
end Case_Body;
