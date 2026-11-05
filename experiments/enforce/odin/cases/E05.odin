package probe_case
import m "probe:model"
case_body :: proc "contextless" (g: m.Grants) -> u32 {
	a := m.domain_on(g.gpu)
	return m.gpu_id(m.enable_qchannel(m.release_reset(m.assert_reset(m.clocks_on(a))), g.rcsu)) // @ok
	return m.gpu_id(m.enable_qchannel(m.release_reset(m.assert_reset(a)), g.rcsu)) // @bad
}
@(export) entry :: proc "c" () { _ = case_body({}) }
