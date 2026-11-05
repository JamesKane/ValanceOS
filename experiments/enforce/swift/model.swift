// The probe model in Embedded Swift 6.4. fileprivate is the wall: the cases
// are another file. Lifetimes need an experimental feature.
import _Volatile

@inline(__always) func rd(_ a: UInt) -> UInt32 {
    unsafe VolatileMappedRegister<UInt32>(unsafeBitPattern: a).load()
}
@inline(__always) func wr(_ a: UInt, _ v: UInt32) {
    unsafe VolatileMappedRegister<UInt32>(unsafeBitPattern: a).store(v)
}

let gpuRcsu: UInt = 0x1500_0000
let gpuRegs: UInt = 0x1501_0000
let mboxPmTx: UInt = 0x0659_0000

public protocol Access {}
public protocol Readable: Access {}
public protocol Writable: Access {}
public enum Ro: Readable {}
public enum Rw: Readable, Writable {}

@frozen public struct Reg<A: Access> {
    let addr: UInt
    fileprivate init(_ a: UInt) { addr = a }
}
extension Reg where A: Readable { public func read() -> UInt32 { rd(addr) } }
extension Reg where A: Writable { public func write(_ v: UInt32) { wr(addr, v) } }

@frozen public struct Rcsu: ~Copyable {
    fileprivate init() {}
    public func pgctrl() -> Reg<Rw> { Reg(gpuRcsu + 0x218) }
    public func fuses() -> Reg<Ro> { Reg(gpuRcsu + 0x304) }
}

@frozen public struct Mailbox: ~Copyable {
    fileprivate init() {}
    public func setWatermark<let W: Int>(_: Words<W>) { wr(mboxPmTx + 0xB8, UInt32(W)) }
}
public struct Words<let W: Int> { public init() {} }

public enum Off {}; public enum DomainOn {}; public enum Clocked {}
public enum InReset {}; public enum Released {}; public enum Ready {}
@frozen public struct Gpu<S>: ~Copyable { fileprivate init() {} }
extension Gpu where S == Off { public consuming func domainOn() -> Gpu<DomainOn> { Gpu<DomainOn>() } }
extension Gpu where S == DomainOn { public consuming func clocksOn() -> Gpu<Clocked> { Gpu<Clocked>() } }
extension Gpu where S == Clocked { public consuming func assertReset() -> Gpu<InReset> { Gpu<InReset>() } }
extension Gpu where S == InReset { public consuming func releaseReset() -> Gpu<Released> { Gpu<Released>() } }
extension Gpu where S == Released {
    public consuming func enableQchannel(_ r: borrowing Rcsu) -> Gpu<Ready> {
        r.pgctrl().write(r.pgctrl().read() | 1)
        return Gpu<Ready>()
    }
}
extension Gpu where S == Ready { public func id() -> UInt32 { rd(gpuRegs) } }

@frozen public struct Stream<let N: Int>: ~Copyable { fileprivate init() {} }

public enum Cached {}; public enum Clean {}
@frozen public struct Buffer<C>: ~Copyable {
    let addr: UInt
    fileprivate init(_ a: UInt) { addr = a }
    public func fill(_ v: UInt32) { wr(addr, v) }
}
extension Buffer where C == Cached {
    public consuming func clean() -> Buffer<Clean> { Buffer<Clean>(addr) }
}

@frozen public struct Dpu<let N: Int>: ~Copyable {
    fileprivate init() {}
    @_lifetime(&self)
    public mutating func power() -> Lease<N> { Lease<N>(&self) }
    public mutating func bind(_ s: consuming Stream<N>) {}
}
@frozen public struct Lease<let N: Int>: ~Copyable, ~Escapable {
    @_lifetime(&d)
    fileprivate init(_ d: inout Dpu<N>) {}
    @_lifetime(borrow self)
    public func regs() -> Regs<N> { Regs<N>(self) }
    public func scanout(_ b: consuming Buffer<Clean>) -> Loan<N> { Loan<N>(b) }
}
@frozen public struct Regs<let N: Int>: ~Escapable {
    @_lifetime(borrow l)
    fileprivate init(_ l: borrowing Lease<N>) {}
    public func status() -> UInt32 { rd(0x1401_0000 + UInt(N) * 0x7_0000) }
}

// The nearest thing to linear: deinit runs, so a dropped loan is a run-time
// trap, not a compile error.
@frozen public struct Loan<let N: Int>: ~Copyable {
    var addr: UInt
    fileprivate init(_ b: consuming Buffer<Clean>) { addr = b.addr }
    public consuming func retire() -> Buffer<Clean> {
        let a = addr
        discard self
        return Buffer<Clean>(a)
    }
    deinit { fatalError("a Loan was dropped, not retired") }
}

@frozen public struct ThreadCtx: ~Copyable { fileprivate init() {} }
@frozen public struct IrqCtx: ~Copyable { fileprivate init() {} }
public func sleep(_ c: borrowing ThreadCtx) {}

public protocol Wire: BitwiseCopyable {}
extension UInt32: Wire {}
extension UInt64: Wire {}
public func send<M: Wire>(_ m: M) {}

public struct Win { public var base: UInt64; public var size: UInt64
    public init(_ b: UInt64, _ s: UInt64) { base = b; size = s } }

public final class Counter {
    var n: UInt32 = 0
    public init() {}
    public func bump() { n += 1 }
}
@frozen public struct Core: ~Copyable { fileprivate init() {} }
public func runOn(_ c: consuming Core, _ f: @Sendable () -> Void) { f() }

public struct Nvme { let base: UInt
    public func ring(_ q: borrowing Queue) { wr(base + 0x1000, q.n) } }
public struct Queue { let n: UInt32 }
public func discover<R>(_ base: UInt, _ f: (Nvme, Queue) -> R) -> R {
    f(Nvme(base: base), Queue(n: 0))
}

@frozen public struct Grants: ~Copyable {
    public var gpu: Gpu<Off>; public var rcsu: Rcsu; public var mbox: Mailbox
    public var dpu3: Dpu<3>; public var dpu4: Dpu<4>
    public var stream3: Stream<3>; public var stream4: Stream<4>
    public var buf: Buffer<Cached>; public var thread: ThreadCtx; public var irq: IrqCtx
    public var core1: Core
    fileprivate init() {
        gpu = Gpu(); rcsu = Rcsu(); mbox = Mailbox(); dpu3 = Dpu(); dpu4 = Dpu()
        stream3 = Stream(); stream4 = Stream(); buf = Buffer(0x8000_0000)
        thread = ThreadCtx(); irq = IrqCtx(); core1 = Core()
    }
}
