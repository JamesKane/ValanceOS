with Model.Mmio; use Model.Mmio;
package body Model.Nvme_Unit is
   function Open return Queue is (N => 0);
   procedure Ring (Q : Queue) is begin Wr (Base + 16#1000#, Q.N); end Ring;
end Model.Nvme_Unit;
