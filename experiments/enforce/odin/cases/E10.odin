package probe_case
import m "probe:model"
case_body :: proc "contextless" (g: m.Grants) {
	v := m.reg_read(m.rcsu_fuses(g.rcsu))
	m.reg_write(m.rcsu_pgctrl(g.rcsu), v) // @ok
	m.reg_write(m.rcsu_fuses(g.rcsu), v) // @bad
}
@(export) entry :: proc "c" () { case_body({}) }
