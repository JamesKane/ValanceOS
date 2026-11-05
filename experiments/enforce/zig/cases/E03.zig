const m = @import("model.zig");
fn give(_: m.Gpu(.off)) void {}
fn case(g: m.Grants) void {
    const gpu = g.gpu;
    _ = gpu.domainOn();
    give(gpu); // @bad
}
export fn entry() void { _ = case(.{}); }
