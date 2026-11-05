#include "model.hpp"
using namespace model;
void case_body(Grants g) {
    u32 v = g.rcsu.fuses().read();
    g.rcsu.pgctrl().write(v); // @ok
    g.rcsu.fuses().write(v); // @bad
}
