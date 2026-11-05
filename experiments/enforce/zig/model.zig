//! The probe model in Zig 0.16. Zig has no private fields, so a leading
//! underscore is all that marks one. Its strength is comptime.
const std = @import("std");

const gpu_rcsu: usize = 0x1500_0000;
const gpu_regs: usize = 0x1501_0000;
const mbox_pm_tx: usize = 0x0659_0000;

fn rd(a: usize) u32 { return @as(*volatile u32, @ptrFromInt(a)).*; }
fn wr(a: usize, v: u32) void { @as(*volatile u32, @ptrFromInt(a)).* = v; }

pub const Access = enum { ro, rw };
pub fn Reg(comptime addr: usize, comptime access: Access) type {
    return struct {
        pub fn read(_: @This()) u32 { return rd(addr); }
        pub fn write(_: @This(), v: u32) void {
            if (access == .ro) @compileError("write to a read-only register");
            wr(addr, v);
        }
    };
}

pub const Rcsu = struct {
    pub fn pgctrl(_: Rcsu) Reg(gpu_rcsu + 0x218, .rw) { return .{}; }
    pub fn fuses(_: Rcsu) Reg(gpu_rcsu + 0x304, .ro) { return .{}; }
};

pub const Mailbox = struct {
    pub fn setWatermark(_: Mailbox, comptime words: u32) void {
        if (words > 32) @compileError("FIFO_WM above the FIFO's depth");
        wr(mbox_pm_tx + 0xB8, words);
    }
};

pub const State = enum { off, domain_on, clocked, in_reset, released, ready };
pub fn Gpu(comptime s: State) type {
    return struct {
        const Self = @This();
        fn need(comptime want: State) void {
            if (s != want) @compileError("GPU bring-up out of order");
        }
        pub fn domainOn(_: Self) Gpu(.domain_on) { need(.off); return .{}; }
        pub fn clocksOn(_: Self) Gpu(.clocked) { need(.domain_on); return .{}; }
        pub fn assertReset(_: Self) Gpu(.in_reset) { need(.clocked); return .{}; }
        pub fn releaseReset(_: Self) Gpu(.released) { need(.in_reset); return .{}; }
        pub fn enableQchannel(_: Self, r: Rcsu) Gpu(.ready) {
            need(.released);
            r.pgctrl().write(r.pgctrl().read() | 1);
            return .{};
        }
        pub fn id(_: Self) u32 { need(.ready); return rd(gpu_regs); }
    };
}

pub fn Stream(comptime n: usize) type { return struct { pub const instance = n; _p: u0 = 0 }; }

pub const Coherence = enum { cached, clean };
pub fn Buffer(comptime c: Coherence) type {
    return struct {
        const Self = @This();
        addr: usize,
        pub fn clean(self: Self) Buffer(.clean) { return .{ .addr = self.addr }; }
        pub fn fill(self: Self, v: u32) void { wr(self.addr, v); }
        pub const coherence = c;
    };
}

pub fn Loan(comptime n: usize) type {
    return struct {
        const Self = @This();
        pub const instance = n;
        b: Buffer(.clean),
        pub fn retire(self: Self) Buffer(.clean) { return self.b; }
    };
}

pub fn Regs(comptime n: usize) type {
    return struct {
        pub fn status(_: @This()) u32 { return rd(0x1401_0000 + n * 0x7_0000); }
    };
}
pub fn Lease(comptime n: usize) type {
    return struct {
        const Self = @This();
        pub fn regs(_: Self) Regs(n) { return .{}; }
        pub fn scanout(_: Self, b: Buffer(.clean)) Loan(n) { return .{ .b = b }; }
        pub fn end(_: Self) void {}
    };
}
pub fn Dpu(comptime n: usize) type {
    return struct {
        const Self = @This();
        pub fn power(_: *Self) Lease(n) { return .{}; }
        pub fn bind(_: *Self, _: Stream(n)) void {}
    };
}

pub const ThreadCtx = struct { _p: u0 = 0 };
pub const IrqCtx = struct { _p: u0 = 0 };
pub fn sleep(_: *const ThreadCtx) void {}

fn checkWire(comptime T: type) void {
    switch (@typeInfo(T)) {
        .int, .bool => {},
        .@"struct" => |s| for (s.fields) |f| checkWire(f.type),
        .array => |a| checkWire(a.child),
        else => @compileError("this can't cross a domain: " ++ @typeName(T)),
    }
}
pub fn send(m: anytype) void {
    comptime checkWire(@TypeOf(m));
}

pub const Win = struct { base: u64, size: u64 };
pub fn checkMachine(comptime w: []const Win) void {
    for (w, 0..) |a, i| for (w[i + 1 ..]) |b| {
        if (a.base < b.base + b.size and b.base < a.base + a.size)
            @compileError("two windows overlap");
    };
}

pub const Counter = struct {
    n: u32 = 0,
    pub fn bump(self: *Counter) void { self.n += 1; }
};
pub const Core = struct { _p: u0 = 0 };
pub fn runOn(_: Core, comptime f: anytype, arg: anytype) void { f(arg); }

pub const Nvme = struct {
    base: usize,
    pub fn ring(self: Nvme, q: Queue) void { wr(self.base + 0x1000, q.n); }
};
pub const Queue = struct { n: u32 };
pub fn discover(base: usize) struct { Nvme, Queue } { return .{ .{ .base = base }, .{ .n = 0 } }; }

pub const Grants = struct {
    gpu: Gpu(.off) = .{}, rcsu: Rcsu = .{}, mbox: Mailbox = .{},
    dpu3: Dpu(3) = .{}, dpu4: Dpu(4) = .{},
    stream3: Stream(3) = .{}, stream4: Stream(4) = .{},
    buf: Buffer(.cached) = .{ .addr = 0x8000_0000 },
    thread: ThreadCtx = .{}, irq: IrqCtx = .{}, core1: Core = .{},
};
