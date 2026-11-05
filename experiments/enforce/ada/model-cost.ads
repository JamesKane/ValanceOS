--  Only for cost/run.sh: a child of Model, so it can make the tokens.
package Model.Cost is
   function Run return U32 with Export, Convention => C, External_Name => "bringup";
end Model.Cost;
