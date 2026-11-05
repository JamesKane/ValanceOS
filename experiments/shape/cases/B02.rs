#![no_std]
#![forbid(unsafe_code)]
use qos::*;
// Sky1 and K3 share a VPU class: a proof from one is not a proof for the other.
pub fn case(l: &Lease<sky1::Vpu>, k: &Lease<k3::Vpu>, loan: Loan<sky1::Vpu>, other: Loan<k3::Vpu>) {
    let (kr, lr) = (k.window(), l.window());
    let _ = loan.try_retire(|_| kr.quiet::<k3::Vpu>(&other)); // @bad
    let _ = loan.try_retire(|l| lr.quiet::<sky1::Vpu>(l)); // @ok
}
