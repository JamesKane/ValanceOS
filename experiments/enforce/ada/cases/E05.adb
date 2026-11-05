with Model; use Model;
function Case_Body (G : Gpu_Off; R : Rcsu) return U32 is
   A : constant Gpu_Domain_On := Domain_On (G);
begin
   return Id (Enable_Qchannel (Release_Reset (Assert_Reset (Clocks_On (A))), R)); -- @ok
   return Id (Enable_Qchannel (Release_Reset (Assert_Reset (A)), R)); -- @bad
end Case_Body;
