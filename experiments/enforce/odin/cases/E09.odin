package probe_case
import m "probe:model"
case_body :: proc "contextless" (g: m.Grants) {
	d := g.dpu4
	lease := m.dpu_power(&d)
	loan := m.scanout(lease, g.buf) // @bad
	loan := m.scanout(lease, m.buffer_clean(g.buf)) // @ok
	_ = m.retire(loan)
}
@(export) entry :: proc "c" () { case_body({}) }
