#include "model.hpp"
using namespace model;
void case_body(Grants g) {
    auto lease = g.dpu4.power();
    auto loan = lease.scanout(std::move(g.buf)); // @bad
    auto loan = lease.scanout(std::move(g.buf).clean()); // @ok
    auto b = std::move(loan).retire();
}
