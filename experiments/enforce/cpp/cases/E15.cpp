#include "model.hpp"
using namespace model;
constexpr Win m[] = {
    {0x14010000, 0x20000}, // DPU0
    {0x14080000, 0x20000}, // DPU1
    {0x14090000, 0x20000}, // @bad
};
static_assert(machine_ok(m), "two windows overlap");
void case_body(Grants) {}
