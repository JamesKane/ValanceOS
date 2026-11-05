package probe_case
import m "probe:model"
case_body :: proc "contextless" (g: m.Grants) {
	a, qa := m.discover(0x1000)
	b, qb := m.discover(0x2000)
	m.ring(a, qa)
	m.ring(b, qb)
	m.ring(a, qb) // @bad
}
@(export) entry :: proc "c" () { case_body({}) }
