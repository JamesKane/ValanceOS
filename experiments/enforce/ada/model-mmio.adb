with System.Storage_Elements;
package body Model.Mmio is
   use System.Storage_Elements;
   function Rd (A : U64) return U32 is
      R : U32 with Import, Volatile, Address => To_Address (Integer_Address (A));
   begin
      return R;
   end Rd;
   procedure Wr (A : U64; V : U32) is
      R : U32 with Import, Volatile, Address => To_Address (Integer_Address (A));
   begin
      R := V;
   end Wr;
end Model.Mmio;
