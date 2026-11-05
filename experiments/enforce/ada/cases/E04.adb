with Model; use Model;
function Case_Body (G : Gpu_Off; R : Rcsu) return U32 is
begin
   return Id (G); -- @bad
   return Id (Enable_Qchannel (Release_Reset (Assert_Reset (Clocks_On (Domain_On (G)))), R)); -- @ok
end Case_Body;
