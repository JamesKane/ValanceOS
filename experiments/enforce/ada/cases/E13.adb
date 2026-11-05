with Model; use Model;
procedure Case_Body (C : Irq_Ctx; T : Thread_Ctx) is
begin
   Sleep (T); -- @ok
   Sleep (C); -- @bad
end Case_Body;
