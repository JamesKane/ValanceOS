#include "model.hpp"
using namespace model;
void case_body(Grants g) {
    g.dpu4.bind(std::move(g.stream4)); // @ok
    Stream<4> copy = g.stream4; // @bad
}
