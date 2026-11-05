package probe_case
import m "probe:model"
give :: proc "contextless" (g: m.Gpu(m.Off)) {}
case_body :: proc "contextless" (g: m.Grants) {
	gpu := g.gpu
	_ = m.domain_on(gpu)
	give(gpu) // @bad
}
@(export) entry :: proc "c" () { case_body({}) }
