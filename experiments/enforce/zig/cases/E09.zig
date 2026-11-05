const m = @import("model.zig");
fn case(g: m.Grants) void {
    var d = g.dpu4;
    const lease = d.power();
    const loan = lease.scanout(g.buf); // @bad
    const loan = lease.scanout(g.buf.clean()); // @ok
    _ = loan.retire();
}
export fn entry() void { _ = case(.{}); }
