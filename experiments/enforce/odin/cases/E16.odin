package probe_case
import m "probe:model"
case_body :: proc "contextless" (g: m.Grants) {
	c: m.Counter
	m.run_on(g.core1, m.counter_bump, &c)
	m.counter_bump(&c) // @bad
}
@(export) entry :: proc "c" () { case_body({}) }
