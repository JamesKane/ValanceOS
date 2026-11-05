--  A device found at run time. Base isn't static, yet each instantiation is
--  still a new type: generics are generative.
generic
   Base : U64;
package Model.Nvme_Unit is
   type Queue (<>) is limited private;
   function Open return Queue;
   procedure Ring (Q : Queue);
private
   type Queue is limited record N : U32; end record;
end Model.Nvme_Unit;
