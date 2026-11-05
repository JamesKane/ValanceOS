const m = @import("model.zig");
fn case(g: m.Grants) void {
    _ = g;
    const forged: m.Gpu(.ready) = .{}; // @bad
    _ = forged.id(); // @bad
}
export fn entry() void { _ = case(.{}); }
