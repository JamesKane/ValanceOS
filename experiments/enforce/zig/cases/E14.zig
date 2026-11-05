const m = @import("model.zig");
const Good = struct { a: u32, b: u64 };
const Bad = struct { a: u32, p: ?*const u8 }; // @bad
fn case(g: m.Grants) void {
    _ = g;
    m.send(Good{ .a = 1, .b = 2 });
    m.send(Bad{ .a = 1, .p = null }); // @bad
}
export fn entry() void { _ = case(.{}); }
