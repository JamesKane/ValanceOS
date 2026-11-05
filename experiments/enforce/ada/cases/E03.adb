with Model; use Model;
procedure Case_Body (G : Gpu_Off) is
   procedure Give (X : Gpu_Off) is null;
   On : constant Gpu_Domain_On := Domain_On (G);
   Next : constant Gpu_Clocked := Clocks_On (On);
   pragma Unreferenced (Next);
begin
   Give (G); -- @bad
   null; -- @ok
end Case_Body;
