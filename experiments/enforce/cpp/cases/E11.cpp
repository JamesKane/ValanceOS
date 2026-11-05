#include "model.hpp"
using namespace model;
void case_body(Grants g) {
    g.mbox.set_watermark<32>(); // @ok
    g.mbox.set_watermark<33>(); // @bad
}
