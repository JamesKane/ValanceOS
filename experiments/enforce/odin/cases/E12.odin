package probe_case
import m "probe:model"
case_body :: proc "contextless" (g: m.Grants) {
	d := g.dpu4
	m.dpu_bind(&d, g.stream4) // @ok
	m.dpu_bind(&d, g.stream3) // @bad
}
@(export) entry :: proc "c" () { case_body({}) }
