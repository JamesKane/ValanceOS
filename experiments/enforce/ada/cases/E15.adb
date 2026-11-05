with Model; use Model;
procedure Case_Body is
   --  Named numbers are static; arrays of them aren't, so no loop: each pair
   --  is written out, which a generator would do.
   B0 : constant := 16#1401_0000#;
   B1 : constant := 16#1408_0000#;
   B2 : constant := 16#140A_0000#; -- @ok
   B2 : constant := 16#1409_0000#; -- @bad
   S : constant := 16#2_0000#;
   pragma Compile_Time_Error (not Disjoint (B0, S, B1, S), "two windows overlap");
   pragma Compile_Time_Error (not Disjoint (B0, S, B2, S), "two windows overlap");
   pragma Compile_Time_Error (not Disjoint (B1, S, B2, S), "two windows overlap");
begin
   null;
end Case_Body;
