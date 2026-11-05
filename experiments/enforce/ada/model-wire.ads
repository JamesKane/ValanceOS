--  What may cross a domain boundary. Has_Access_Values is GNAT's, and looks
--  through nested records and arrays.
generic
   type M is private;
package Model.Wire is
   pragma Compile_Time_Error (M'Has_Access_Values, "this can't cross a domain");
   procedure Send (Msg : M) is null;
end Model.Wire;
