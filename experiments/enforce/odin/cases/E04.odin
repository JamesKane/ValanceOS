package probe_case
import m "probe:model"
case_body :: proc "contextless" (g: m.Grants) -> u32 {
	return m.gpu_id(g.gpu) // @bad
	return m.gpu_id(m.enable_qchannel(m.release_reset(m.assert_reset(m.clocks_on(m.domain_on(g.gpu)))), g.rcsu)) // @ok
}
@(export) entry :: proc "c" () { _ = case_body({}) }
