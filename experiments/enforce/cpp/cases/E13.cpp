#include "model.hpp"
using namespace model;
void on_irq(const IrqCtx& c, const ThreadCtx& t) {
    sleep(t); // @ok
    sleep(c); // @bad
}
void case_body(Grants g) { on_irq(g.irq, g.thread); }
