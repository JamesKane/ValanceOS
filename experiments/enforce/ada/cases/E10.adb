with Model; use Model;
procedure Case_Body (R : Rcsu) is
   V : constant U32 := Read (Fuses (R));
begin
   Write (Pgctrl (R), V); -- @ok
   Write (Fuses (R), V); -- @bad
end Case_Body;
