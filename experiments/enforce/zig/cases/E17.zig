const m = @import("model.zig");
fn case(g: m.Grants) void {
    _ = g;
    const a, const qa = m.discover(0x1000);
    const b, const qb = m.discover(0x2000);
    a.ring(qa);
    b.ring(qb);
    a.ring(qb); // @bad
}
export fn entry() void { _ = case(.{}); }
