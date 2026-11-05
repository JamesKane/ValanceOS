package probe_case
import m "probe:model"
// No loops at compile time: each pair is a written-out assertion, which a
// generator would have to emit.
M :: [3]m.Win{
	{0x1401_0000, 0x2_0000}, // DPU0
	{0x1408_0000, 0x2_0000}, // DPU1
	{0x140A_0000, 0x2_0000}, // @ok
	{0x1409_0000, 0x2_0000}, // @bad
}
#assert(M[0].base + M[0].size <= M[1].base || M[1].base + M[1].size <= M[0].base)
#assert(M[0].base + M[0].size <= M[2].base || M[2].base + M[2].size <= M[0].base)
#assert(M[1].base + M[1].size <= M[2].base || M[2].base + M[2].size <= M[1].base)
case_body :: proc "contextless" (g: m.Grants) {}
@(export) entry :: proc "c" () { case_body({}) }
