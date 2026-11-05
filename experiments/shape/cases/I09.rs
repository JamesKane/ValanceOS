#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use sky1::*;
// A Link holds what its side believes. It stays on one thread.
fn sends<T: Send>() {}
pub fn case() {
    sends::<Link<Frame, Ack>>(); // @bad
    sends::<Raiser>(); // @ok
}
