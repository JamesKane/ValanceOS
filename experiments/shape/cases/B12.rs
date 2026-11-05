#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use k3::*;
// K3: a lease on the page of UARTs is no lease on anything else.
pub fn case(l: &Lease<UartPage>) -> u32 {
    let u = l.part::<Vpu>(); // @bad
    let v = u.hardware_id().read(); // @bad
    let u = l.part::<Uart5>(); // @ok
    let v = u.status().read(); // @ok
    v
}
