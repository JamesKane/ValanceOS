const m = @import("model.zig");
fn onIrq(c: *const m.IrqCtx, t: *const m.ThreadCtx) void {
    _ = c; // @ok
    m.sleep(t); // @ok
    m.sleep(c); // @bad
    _ = t; // @bad
}
fn case(g: m.Grants) void { onIrq(&g.irq, &g.thread); }
export fn entry() void { _ = case(.{}); }
