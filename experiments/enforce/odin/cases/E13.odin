package probe_case
import m "probe:model"
on_irq :: proc "contextless" (c: ^m.Irq_Ctx, t: ^m.Thread_Ctx) {
	m.sleep(t) // @ok
	m.sleep(c) // @bad
}
case_body :: proc "contextless" (g: m.Grants) {
	x := g
	on_irq(&x.irq, &x.thread)
}
@(export) entry :: proc "c" () { case_body({}) }
