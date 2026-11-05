with Model.Mmio; use Model.Mmio;
package body Model is
   Gpu_Rcsu : constant U64 := 16#1500_0000#;
   Gpu_Regs : constant U64 := 16#1501_0000#;
   Mbox_Pm_Tx : constant U64 := 16#0659_0000#;

   function Read (R : Ro_Reg) return U32 is (Rd (R.Addr));
   function Read (R : Rw_Reg) return U32 is (Rd (R.Addr));
   procedure Write (R : Rw_Reg; V : U32) is begin Wr (R.Addr, V); end Write;
   function Pgctrl (R : Rcsu) return Rw_Reg is (Addr => Gpu_Rcsu + 16#218#);
   function Fuses (R : Rcsu) return Ro_Reg is (Addr => Gpu_Rcsu + 16#304#);
   procedure Set_Watermark (M : Mailbox; W : Fifo_Words) is
   begin Wr (Mbox_Pm_Tx + 16#B8#, W); end Set_Watermark;

   function Domain_On (G : Gpu_Off) return Gpu_Domain_On is (null record);
   function Clocks_On (G : Gpu_Domain_On) return Gpu_Clocked is (null record);
   function Assert_Reset (G : Gpu_Clocked) return Gpu_In_Reset is (null record);
   function Release_Reset (G : Gpu_In_Reset) return Gpu_Released is (null record);
   function Enable_Qchannel (G : Gpu_Released; R : Rcsu) return Gpu_Ready is
   begin
      Write (Pgctrl (R), Read (Pgctrl (R)) or 1);
      return (null record);
   end Enable_Qchannel;
   function Id (G : Gpu_Ready) return U32 is (Rd (Gpu_Regs));

   function Clean (B : Buffer_Cached) return Buffer_Clean is (Addr => B.Addr);
   procedure Fill (B : Buffer_Clean; V : U32) is begin Wr (B.Addr, V); end Fill;
   procedure Sleep (C : Thread_Ctx) is null;
   procedure Bump (C : in out Counter) is begin C.N := C.N + 1; end Bump;
   procedure Run_On (C : Core; F : not null access procedure) is begin F.all; end Run_On;
end Model;
