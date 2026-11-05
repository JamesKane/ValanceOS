package probe_case
import m "probe:model"
Good :: bit_field u128 { a: u32 | 32, b: u64 | 64 }
Bad :: bit_field u128 { a: u32 | 32, p: ^u8 | 64 } // @bad
case_body :: proc "contextless" (g: m.Grants) {
	m.send(Good{a = 1, b = 2})
	m.send(Bad{a = 1}) // @bad
}
@(export) entry :: proc "c" () { case_body({}) }
