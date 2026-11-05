with Model; use Model;
procedure Case_Body (M : Mailbox) is
begin
   Set_Watermark (M, 32); -- @ok
   Set_Watermark (M, 33); -- @bad
end Case_Body;
