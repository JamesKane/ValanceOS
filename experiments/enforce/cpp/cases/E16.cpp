#include "model.hpp"
using namespace model;
void case_body(Grants g) {
    Counter c;
    run_on(std::move(g.core1), [&] { c.bump(); });
    c.bump(); // @bad
}
