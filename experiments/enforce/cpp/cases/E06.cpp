#include "model.hpp"
using namespace model;
u32 case_body(Grants g) {
    auto lease = g.dpu4.power();
    auto regs = lease.regs();
    std::move(lease).end(); // @bad
    u32 v = regs.status();
    std::move(lease).end(); // @ok
    return v;
}
