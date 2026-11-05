const m = @import("model.zig");
fn case(g: m.Grants) u32 {
    const a = g.gpu.domainOn();
    const b = a.clocksOn(); // @ok
    return b.assertReset().releaseReset().enableQchannel(g.rcsu).id(); // @ok
    return a.assertReset().releaseReset().enableQchannel(g.rcsu).id(); // @bad
}
export fn entry() void { _ = case(.{}); }
