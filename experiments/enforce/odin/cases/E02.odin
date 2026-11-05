package probe_case
import m "probe:model"
case_body :: proc "contextless" (g: m.Grants) {
	d := g.dpu4
	s := g.stream4
	m.dpu_bind(&d, s)
	m.dpu_bind(&d, s) // @bad
}
@(export) entry :: proc "c" () { case_body({}) }
