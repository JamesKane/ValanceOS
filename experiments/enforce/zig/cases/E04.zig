const m = @import("model.zig");
fn case(g: m.Grants) u32 {
    return g.gpu.id(); // @bad
    return g.gpu.domainOn().clocksOn().assertReset().releaseReset().enableQchannel(g.rcsu).id(); // @ok
}
export fn entry() void { _ = case(.{}); }
