const m = @import("model.zig");
fn case(g: m.Grants) void {
    g.mbox.setWatermark(32); // @ok
    g.mbox.setWatermark(33); // @bad
}
export fn entry() void { _ = case(.{}); }
