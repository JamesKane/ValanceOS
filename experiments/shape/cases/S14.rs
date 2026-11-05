#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// The obvious driver struct: a lease and a view of it, side by side.
struct Driver<'a> { lease: Lease<Dpu4>, regs: Regs<'a, Dpu4> } // @bad
fn make<'a>(lease: Lease<Dpu4>) -> Driver<'a> { let regs = lease.window(); Driver { lease, regs } } // @bad
fn frame(lease: Lease<Dpu4>) { { let regs = lease.window(); regs.gcu_control().write(1); } lease.release() } // @ok
pub fn case() {}
