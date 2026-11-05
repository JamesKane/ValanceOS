with Model; use Model;
procedure Case_Body (K : Core) is
   C : Counter;
   procedure Work is
   begin
      Bump (C);
   end Work;
begin
   Run_On (K, Work'Access);
   Bump (C); -- @bad
end Case_Body;
