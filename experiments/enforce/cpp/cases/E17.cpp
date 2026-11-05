#include "model.hpp"
using namespace model;
void case_body(Grants) {
    discover(0x1000, [](auto a, auto qa) {
        discover(0x2000, [&](auto b, auto qb) {
            a.ring(qa);
            b.ring(qb);
            a.ring(qb); // @bad
        });
    });
}
