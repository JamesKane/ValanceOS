#include "model.hpp"
using namespace model;
u32 case_body(Grants g) {
    return g.gpu.id(); // @bad
    return std::move(g.gpu).domain_on().clocks_on().assert_reset().release_reset().enable_qchannel(g.rcsu).id(); // @ok
}
