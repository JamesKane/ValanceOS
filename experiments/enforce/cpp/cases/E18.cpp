#include "model.hpp"
using namespace model;
void case_body(Grants g) {
    g.rcsu.pgctrl().write(1); // @ok
    *reinterpret_cast<volatile u32*>(0x15000218) = 1; // @bad
}
