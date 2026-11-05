package probe_case
import m "probe:model"
case_body :: proc "contextless" (g: m.Grants) {
	m.set_watermark(g.mbox, 32) // @ok
	m.set_watermark(g.mbox, 33) // @bad
}
@(export) entry :: proc "c" () { case_body({}) }
