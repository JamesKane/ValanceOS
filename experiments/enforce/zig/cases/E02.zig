const m = @import("model.zig");
fn case(g: m.Grants) void {
    var d = g.dpu4;
    const s = g.stream4;
    d.bind(s);
    d.bind(s); // @bad
}
export fn entry() void { _ = case(.{}); }
