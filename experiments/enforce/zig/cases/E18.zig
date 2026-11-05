const m = @import("model.zig");
fn case(g: m.Grants) void {
    g.rcsu.pgctrl().write(1); // @ok
    _ = g; // @bad
    @as(*volatile u32, @ptrFromInt(0x1500_0218)).* = 1; // @bad
}
export fn entry() void { _ = case(.{}); }
