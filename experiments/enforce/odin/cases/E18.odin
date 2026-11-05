package probe_case
import m "probe:model"
case_body :: proc "contextless" (g: m.Grants) {
	m.reg_write(m.rcsu_pgctrl(g.rcsu), 1) // @ok
	(^u32)(uintptr(0x1500_0218))^ = 1 // @bad
}
@(export) entry :: proc "c" () { case_body({}) }
