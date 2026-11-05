package probe_case
import m "probe:model"
case_body :: proc "contextless" (g: m.Grants) {
	d := g.dpu4
	lease := m.dpu_power(&d)
	loan := m.scanout(lease, m.buffer_clean(g.buf))
	_ = m.retire(loan) // @ok
	_ = loan // @bad
}
@(export) entry :: proc "c" () { case_body({}) }
