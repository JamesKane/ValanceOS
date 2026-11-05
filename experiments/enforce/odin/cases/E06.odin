package probe_case
import m "probe:model"
case_body :: proc "contextless" (g: m.Grants) -> u32 {
	d := g.dpu4
	lease := m.dpu_power(&d)
	regs := m.lease_regs(lease)
	m.lease_end(lease) // @bad
	v := m.regs_status(regs)
	m.lease_end(lease) // @ok
	return v
}
@(export) entry :: proc "c" () { _ = case_body({}) }
