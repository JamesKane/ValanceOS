--  Each instantiation has its own types, so instance identity is in the type.
generic
   N : Natural;
package Model.Dpu_Unit is
   type Dpu (<>) is limited private;
   type Stream (<>) is limited private;
   type Lease (<>) is limited private;
   type Loan (<>) is limited private;
   function Power (D : Dpu) return Lease;
   procedure Bind (D : Dpu; S : Stream);
   function Status (L : access constant Lease) return U32;
   function Scanout (L : Lease; B : Buffer_Clean) return Loan;
   function Retire (L : Loan) return Buffer_Clean;
private
   type Dpu is limited null record;
   type Stream is limited null record;
   type Lease is limited null record;
   type Loan is limited record Addr : U64; end record;
end Model.Dpu_Unit;
