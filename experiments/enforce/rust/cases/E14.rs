#![no_std]
#![forbid(unsafe_code)]
use model::*;
wire! { struct Good { a: u32, b: u64 } }
wire! { struct Bad { a: u32, p: *const u8 } } // @bad
pub fn case(_g: Grants) {
    send_struct(Good { a: 1, b: 2 });
    send_struct(Bad { a: 1, p: core::ptr::null() }); // @bad
}
