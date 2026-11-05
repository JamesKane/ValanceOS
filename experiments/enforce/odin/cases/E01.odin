package probe_case
import m "probe:model"
case_body :: proc "contextless" (g: m.Grants) {
	forged: m.Gpu(m.Ready) // @bad
	_ = m.gpu_id(forged) // @bad
}
@(export) entry :: proc "c" () { case_body({}) }
