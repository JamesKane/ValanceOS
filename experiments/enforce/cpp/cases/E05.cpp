#include "model.hpp"
using namespace model;
u32 case_body(Grants g) {
    auto a = std::move(g.gpu).domain_on();
    auto b = std::move(a).clocks_on(); // @ok
    return std::move(b).assert_reset().release_reset().enable_qchannel(g.rcsu).id(); // @ok
    return std::move(a).assert_reset().release_reset().enable_qchannel(g.rcsu).id(); // @bad
}
