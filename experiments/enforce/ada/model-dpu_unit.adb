with Model.Mmio; use Model.Mmio;
package body Model.Dpu_Unit is
   function Power (D : Dpu) return Lease is (null record);
   procedure Bind (D : Dpu; S : Stream) is null;
   function Status (L : access constant Lease) return U32 is
     (Rd (16#1401_0000# + U64 (N) * 16#7_0000#));
   function Scanout (L : Lease; B : Buffer_Clean) return Loan is (Addr => B.Addr);
   function Retire (L : Loan) return Buffer_Clean is (Addr => L.Addr);
end Model.Dpu_Unit;
