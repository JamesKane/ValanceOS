#include "model.hpp"
using namespace model;
void give(Gpu<Off>&&) {}
void case_body(Grants g) {
    auto on = std::move(g.gpu).domain_on();
    give(std::move(g.gpu)); // @bad
}
