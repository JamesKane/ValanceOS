#include "model.hpp"
using namespace model;
void case_body(Grants g) {
    auto lease = g.dpu4.power();
    auto b = std::move(g.buf).clean();
    b.fill(1);
    auto loan = lease.scanout(std::move(b));
    b.fill(2); // @bad
    std::move(loan).retire().fill(3);
}
