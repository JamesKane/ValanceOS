const m = @import("model.zig");
fn case(g: m.Grants) void {
    var d = g.dpu4;
    d.bind(g.stream4); // @ok
    d.bind(g.stream3); // @bad
}
export fn entry() void { _ = case(.{}); }
