#include "model.hpp"
using namespace model;
void case_body(Grants g) {
    g.dpu4.bind(std::move(g.stream4)); // @ok
    g.dpu4.bind(std::move(g.stream3)); // @bad
}
