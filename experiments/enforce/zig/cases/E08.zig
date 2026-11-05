const m = @import("model.zig");
fn case(g: m.Grants) void {
    var d = g.dpu4;
    const lease = d.power();
    const b = g.buf.clean();
    b.fill(1);
    const loan = lease.scanout(b);
    b.fill(2); // @bad
    loan.retire().fill(3);
}
export fn entry() void { _ = case(.{}); }
