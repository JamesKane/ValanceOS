const m = @import("model.zig");
fn case(g: m.Grants) void {
    const v = g.rcsu.fuses().read();
    g.rcsu.pgctrl().write(v); // @ok
    g.rcsu.fuses().write(v); // @bad
}
export fn entry() void { _ = case(.{}); }
