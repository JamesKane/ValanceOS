package body Model.Cost is
   function Run return U32 is
      G : Gpu_Off := (null record);
      R : Rcsu := (null record);
   begin
      return Id (Enable_Qchannel (Release_Reset (Assert_Reset (Clocks_On (Domain_On (G)))), R));
   end Run;
end Model.Cost;
