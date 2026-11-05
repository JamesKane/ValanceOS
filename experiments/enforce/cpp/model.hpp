// The probe model in C++26 (GCC 16, with reflection). Deleted copies and
// private constructors are the walls; a moved-from object stays nameable.
#pragma once
#include <cstdint>
#include <meta>
#include <type_traits>
#include <utility>
namespace model {
using u32 = std::uint32_t; using u64 = std::uint64_t; using usize = std::uintptr_t;
inline u32 rd(usize a) { return *reinterpret_cast<volatile u32*>(a); }
inline void wr(usize a, u32 v) { *reinterpret_cast<volatile u32*>(a) = v; }
constexpr usize gpu_rcsu = 0x15000000, gpu_regs = 0x15010000, mbox_pm_tx = 0x06590000;
struct Boot; struct Grants;
struct Move { Move() = default; Move(const Move&) = delete; Move& operator=(const Move&) = delete;
              Move(Move&&) = default; Move& operator=(Move&&) = default; };

enum class Access { ro, rw };
template <usize Addr, Access A> struct Reg {
    u32 read() const { return rd(Addr); }
    void write(u32 v) const requires (A == Access::rw) { wr(Addr, v); }
};
class Rcsu : Move { Rcsu() = default; friend struct Boot; friend struct Grants; public:
    Reg<gpu_rcsu + 0x218, Access::rw> pgctrl() const { return {}; }
    Reg<gpu_rcsu + 0x304, Access::ro> fuses() const { return {}; }
};
class Mailbox : Move { Mailbox() = default; friend struct Boot; friend struct Grants; public:
    template <u32 Words> requires (Words <= 32)
    void set_watermark() const { wr(mbox_pm_tx + 0xB8, Words); }
};

struct Off {}; struct DomainOn {}; struct Clocked {}; struct InReset {}; struct Released {}; struct Ready {};
template <class S> class Gpu : Move {
    Gpu() = default; friend struct Boot; friend struct Grants; template <class> friend class Gpu;
public:
    Gpu<DomainOn> domain_on() && requires std::is_same_v<S, Off> { return {}; }
    Gpu<Clocked> clocks_on() && requires std::is_same_v<S, DomainOn> { return {}; }
    Gpu<InReset> assert_reset() && requires std::is_same_v<S, Clocked> { return {}; }
    Gpu<Released> release_reset() && requires std::is_same_v<S, InReset> { return {}; }
    Gpu<Ready> enable_qchannel(const Rcsu& r) && requires std::is_same_v<S, Released> {
        r.pgctrl().write(r.pgctrl().read() | 1); return {};
    }
    u32 id() const requires std::is_same_v<S, Ready> { return rd(gpu_regs); }
};

template <int N> class Stream : Move { Stream() = default; friend struct Boot; friend struct Grants; };
struct Cached {}; struct Clean {};
template <class C> class Buffer : Move {
    usize addr; explicit Buffer(usize a) : addr(a) {}
    friend struct Boot; friend struct Grants; template <class> friend class Buffer; template <int> friend class Loan;
public:
    Buffer<Clean> clean() && requires std::is_same_v<C, Cached> { return Buffer<Clean>(addr); }
    void fill(u32 v) const { wr(addr, v); }
};
template <int N> class Loan : Move {
    Buffer<Clean> b; explicit Loan(Buffer<Clean>&& x) : b(std::move(x)) {}
    template <int> friend class Lease;
public:
    [[nodiscard]] Buffer<Clean> retire() && { return std::move(b); }
};
template <int N> class Regs { template <int> friend class Lease; Regs() = default; public:
    u32 status() const { return rd(0x14010000 + N * 0x70000); }
};
template <int N> class Lease : Move { template <int> friend class Dpu; Lease() = default; public:
    Regs<N> regs() const { return {}; }
    [[nodiscard]] Loan<N> scanout(Buffer<Clean>&& b) const { return Loan<N>(std::move(b)); }
    void end() && {}
};
template <int N> class Dpu : Move { Dpu() = default; friend struct Boot; friend struct Grants; public:
    [[nodiscard]] Lease<N> power() { return {}; }
    void bind(Stream<N>&&) {}
};

class ThreadCtx : Move { ThreadCtx() = default; friend struct Boot; friend struct Grants; };
class IrqCtx : Move { IrqCtx() = default; friend struct Boot; friend struct Grants; };
inline void sleep(const ThreadCtx&) {}

template <class T> consteval bool is_wire() {
    if constexpr (std::is_integral_v<T>) return true;
    else if constexpr (std::is_class_v<T>) {
        constexpr auto ctx = std::meta::access_context::unchecked();
        bool ok = true;
        template for (constexpr auto m : std::define_static_array(std::meta::nonstatic_data_members_of(^^T, ctx)))
            ok = ok && is_wire<typename [: std::meta::type_of(m) :]>();
        return ok;
    } else return false;
}
template <class M> void send(const M&) { static_assert(is_wire<M>(), "this can't cross a domain"); }

struct Win { u64 base, size; };
template <std::size_t K> consteval bool machine_ok(const Win (&w)[K]) {
    for (std::size_t i = 0; i < K; i++)
        for (std::size_t j = i + 1; j < K; j++)
            if (w[i].base < w[j].base + w[j].size && w[j].base < w[i].base + w[i].size) return false;
    return true;
}

struct Counter { u32 n = 0; void bump() { n++; } };
class Core : Move { Core() = default; friend struct Boot; friend struct Grants; };
template <class F> void run_on(Core&&, F f) { f(); }

// A unique type per call site: the lambda in the default argument.
template <class Tag> struct Queue { u32 n = 0; };
template <class Tag> struct Nvme { usize base; void ring(const Queue<Tag>& q) const { wr(base + 0x1000, q.n); } };
template <class Tag = decltype([] {}), class F> auto discover(usize base, F f) {
    return f(Nvme<Tag>{base}, Queue<Tag>{});
}

struct Grants {
    Gpu<Off> gpu; Rcsu rcsu; Mailbox mbox; Dpu<3> dpu3; Dpu<4> dpu4;
    Stream<3> stream3; Stream<4> stream4; Buffer<Cached> buf;
    ThreadCtx thread; IrqCtx irq; Core core1;
private:
    friend struct Boot; Grants() : buf(0x80000000) {}
};
struct Boot { static Grants grants() { return {}; } };
}
