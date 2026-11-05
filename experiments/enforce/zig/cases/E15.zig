const m = @import("model.zig");
comptime {
    m.checkMachine(&.{
        .{ .base = 0x1401_0000, .size = 0x2_0000 }, // DPU0
        .{ .base = 0x1408_0000, .size = 0x2_0000 }, // DPU1
        .{ .base = 0x1409_0000, .size = 0x2_0000 }, // @bad
    });
}
fn case(g: m.Grants) void { _ = g; }
export fn entry() void { _ = case(.{}); }
