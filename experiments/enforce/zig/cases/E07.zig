const m = @import("model.zig");
fn case(g: m.Grants) void {
    var d = g.dpu4;
    const lease = d.power();
    const loan = lease.scanout(g.buf.clean());
    _ = loan.retire(); // @ok
    _ = loan; // @bad
}
export fn entry() void { _ = case(.{}); }
