--  The probe model in Ada 2022. "(<>) is limited private" is the wall: no
--  copy, no declaration without a value, and only this package makes one.
--  The spec must not name System: the driver config in driver.adc forbids
--  it, and that check reaches every spec a driver can see.
package Model is
   type U32 is mod 2 ** 32;
   type U64 is mod 2 ** 64;

   type Ro_Reg (<>) is limited private;
   type Rw_Reg (<>) is limited private;
   function Read (R : Ro_Reg) return U32 with Inline;
   function Read (R : Rw_Reg) return U32 with Inline;
   procedure Write (R : Rw_Reg; V : U32) with Inline;

   type Rcsu (<>) is limited private;
   function Pgctrl (R : Rcsu) return Rw_Reg with Inline;
   function Fuses (R : Rcsu) return Ro_Reg with Inline;

   --  The mailbox FIFO is 32 deep.
   subtype Fifo_Words is U32 range 0 .. 32;
   type Mailbox (<>) is limited private;
   procedure Set_Watermark (M : Mailbox; W : Fifo_Words) with Inline;

   type Gpu_Off (<>) is limited private;
   type Gpu_Domain_On (<>) is limited private;
   type Gpu_Clocked (<>) is limited private;
   type Gpu_In_Reset (<>) is limited private;
   type Gpu_Released (<>) is limited private;
   type Gpu_Ready (<>) is limited private;
   function Domain_On (G : Gpu_Off) return Gpu_Domain_On with Inline;
   function Clocks_On (G : Gpu_Domain_On) return Gpu_Clocked with Inline;
   function Assert_Reset (G : Gpu_Clocked) return Gpu_In_Reset with Inline;
   function Release_Reset (G : Gpu_In_Reset) return Gpu_Released with Inline;
   function Enable_Qchannel (G : Gpu_Released; R : Rcsu) return Gpu_Ready with Inline;
   function Id (G : Gpu_Ready) return U32 with Inline;

   type Buffer_Cached (<>) is limited private;
   type Buffer_Clean (<>) is limited private;
   function Clean (B : Buffer_Cached) return Buffer_Clean with Inline;
   procedure Fill (B : Buffer_Clean; V : U32) with Inline;

   type Thread_Ctx (<>) is limited private;
   type Irq_Ctx (<>) is limited private;
   procedure Sleep (C : Thread_Ctx) with Inline;

   type Counter is limited record N : U32 := 0; end record;
   procedure Bump (C : in out Counter) with Inline;
   type Core (<>) is limited private;
   procedure Run_On (C : Core; F : not null access procedure);

   function Disjoint (B1, S1, B2, S2 : Long_Long_Integer) return Boolean is
     (B1 + S1 <= B2 or else B2 + S2 <= B1) with Static;

private
   type Ro_Reg is limited record Addr : U64; end record;
   type Rw_Reg is limited record Addr : U64; end record;
   type Rcsu is limited null record;
   type Mailbox is limited null record;
   type Gpu_Off is limited null record;
   type Gpu_Domain_On is limited null record;
   type Gpu_Clocked is limited null record;
   type Gpu_In_Reset is limited null record;
   type Gpu_Released is limited null record;
   type Gpu_Ready is limited null record;
   type Buffer_Cached is limited record Addr : U64; end record;
   type Buffer_Clean is limited record Addr : U64; end record;
   type Thread_Ctx is limited null record;
   type Irq_Ctx is limited null record;
   type Core is limited null record;
end Model;
