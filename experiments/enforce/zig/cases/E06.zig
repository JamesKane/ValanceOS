const m = @import("model.zig");
fn case(g: m.Grants) u32 {
    var d = g.dpu4;
    const lease = d.power();
    const regs = lease.regs();
    lease.end(); // @bad
    const v = regs.status();
    lease.end(); // @ok
    return v;
}
export fn entry() void { _ = case(.{}); }
