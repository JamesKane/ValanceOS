with Model; use Model;
with Model.Wire;
procedure Case_Body is
   type Ptr is access all U32; -- @bad
   type Good is record A : U32; B : U64; end record;
   type Bad is record A : U32; P : Ptr; end record; -- @bad
   package Wg is new Model.Wire (Good);
   package Wb is new Model.Wire (Bad); -- @bad
begin
   Wg.Send ((A => 1, B => 2));
   Wb.Send ((A => 1, P => null)); -- @bad
end Case_Body;
