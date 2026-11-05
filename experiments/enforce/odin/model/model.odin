// The probe model in Odin. There are no methods and no private fields, and
// every type has a usable zero value. @(private) hides names, not values.
package model

import "base:intrinsics"

GPU_RCSU :: uintptr(0x1500_0000)
GPU_REGS :: uintptr(0x1501_0000)
MBOX_PM_TX :: uintptr(0x0659_0000)

@(private) rd :: #force_inline proc "contextless" (a: uintptr) -> u32 {
	return intrinsics.volatile_load((^u32)(a))
}
@(private) wr :: #force_inline proc "contextless" (a: uintptr, v: u32) {
	intrinsics.volatile_store((^u32)(a), v)
}

Ro :: struct {}
Rw :: struct {}
Reg :: struct($ADDR: uintptr, $A: typeid) {}
reg_read :: proc "contextless" (r: Reg($ADDR, $A)) -> u32 { return rd(ADDR) }
reg_write :: proc "contextless" (r: Reg($ADDR, $A), v: u32) where A == Rw { wr(ADDR, v) }

Rcsu :: struct {}
rcsu_pgctrl :: proc "contextless" (r: Rcsu) -> Reg(GPU_RCSU + 0x218, Rw) { return {} }
rcsu_fuses :: proc "contextless" (r: Rcsu) -> Reg(GPU_RCSU + 0x304, Ro) { return {} }

Mailbox :: struct {}
set_watermark :: proc "contextless" (m: Mailbox, $WORDS: u32) where WORDS <= 32 {
	wr(MBOX_PM_TX + 0xB8, WORDS)
}

Off :: struct {}
Domain_On :: struct {}
Clocked :: struct {}
In_Reset :: struct {}
Released :: struct {}
Ready :: struct {}
Gpu :: struct($S: typeid) {}
domain_on :: proc "contextless" (g: Gpu(Off)) -> Gpu(Domain_On) { return {} }
clocks_on :: proc "contextless" (g: Gpu(Domain_On)) -> Gpu(Clocked) { return {} }
assert_reset :: proc "contextless" (g: Gpu(Clocked)) -> Gpu(In_Reset) { return {} }
release_reset :: proc "contextless" (g: Gpu(In_Reset)) -> Gpu(Released) { return {} }
enable_qchannel :: proc "contextless" (g: Gpu(Released), r: Rcsu) -> Gpu(Ready) {
	reg_write(rcsu_pgctrl(r), reg_read(rcsu_pgctrl(r)) | 1)
	return {}
}
gpu_id :: proc "contextless" (g: Gpu(Ready)) -> u32 { return rd(GPU_REGS) }

Stream :: struct($N: int) {}
Dpu :: struct($N: int) {}
Lease :: struct($N: int) {}
Regs :: struct($N: int) {}
Cached :: struct {}
Clean :: struct {}
Buffer :: struct($C: typeid) { addr: uintptr }
Loan :: struct($N: int) { b: Buffer(Clean) }

dpu_power :: proc "contextless" (d: ^Dpu($N)) -> Lease(N) { return {} }
dpu_bind :: proc "contextless" (d: ^Dpu($N), s: Stream(N)) {}
lease_regs :: proc "contextless" (l: Lease($N)) -> Regs(N) { return {} }
lease_end :: proc "contextless" (l: Lease($N)) {}
regs_status :: proc "contextless" (r: Regs($N)) -> u32 { return rd(0x1401_0000 + uintptr(N) * 0x7_0000) }
buffer_clean :: proc "contextless" (b: Buffer(Cached)) -> Buffer(Clean) { return {addr = b.addr} }
buffer_fill :: proc "contextless" (b: Buffer($C), v: u32) { wr(b.addr, v) }
scanout :: proc "contextless" (l: Lease($N), b: Buffer(Clean)) -> Loan(N) { return {b = b} }
retire :: proc "contextless" (l: Loan($N)) -> Buffer(Clean) { return l.b }

Thread_Ctx :: struct {}
Irq_Ctx :: struct {}
sleep :: proc "contextless" (c: ^Thread_Ctx) {}

// A bit_field can hold only scalars, so requiring one keeps pointers out.
send :: proc "contextless" (m: $M) where intrinsics.type_is_bit_field(M) {}

Win :: struct { base, size: u64 }

Counter :: struct { n: u32 }
counter_bump :: proc "contextless" (c: ^Counter) { c.n += 1 }
Core :: struct {}
run_on :: proc "contextless" (c: Core, f: proc "contextless" (^Counter), arg: ^Counter) { f(arg) }

Nvme :: struct { base: uintptr }
Queue :: struct { n: u32 }
discover :: proc "contextless" (base: uintptr) -> (Nvme, Queue) { return {base}, {} }
ring :: proc "contextless" (d: Nvme, q: Queue) { wr(d.base + 0x1000, q.n) }

Grants :: struct {
	gpu: Gpu(Off), rcsu: Rcsu, mbox: Mailbox,
	dpu3: Dpu(3), dpu4: Dpu(4), stream3: Stream(3), stream4: Stream(4),
	buf: Buffer(Cached), thread: Thread_Ctx, irq: Irq_Ctx, core1: Core,
}
