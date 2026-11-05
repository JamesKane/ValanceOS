package probe_case
import m "probe:model"
case_body :: proc "contextless" (g: m.Grants) {
	d := g.dpu4
	lease := m.dpu_power(&d)
	b := m.buffer_clean(g.buf)
	m.buffer_fill(b, 1)
	loan := m.scanout(lease, b)
	m.buffer_fill(b, 2) // @bad
	m.buffer_fill(m.retire(loan), 3)
}
@(export) entry :: proc "c" () { case_body({}) }
