const m = @import("model.zig");
fn bump(c: *m.Counter) void { c.bump(); }
fn case(g: m.Grants) void {
    var c = m.Counter{};
    m.runOn(g.core1, bump, &c);
    c.bump(); // @bad
}
export fn entry() void { _ = case(.{}); }
