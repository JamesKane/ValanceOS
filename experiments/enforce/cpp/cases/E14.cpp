#include "model.hpp"
using namespace model;
struct Good { u32 a; u64 b; };
struct Bad { u32 a; const char* p; }; // @bad
void case_body(Grants) {
    send(Good{1, 2});
    send(Bad{1, nullptr}); // @bad
}
