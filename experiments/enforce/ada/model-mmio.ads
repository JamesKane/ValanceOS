private package Model.Mmio is
   function Rd (A : U64) return U32 with Inline;
   procedure Wr (A : U64; V : U32) with Inline;
end Model.Mmio;
