#![no_std]
#![forbid(unsafe_code)]
use qos::*;
use q8b::*;
// Q8B: PAS shutdown of a running DSP hangs the SoC.
pub fn case(g: Grants, ack: bool) {
    g.running_dsp.pas_shutdown(); // @bad
    if let Ok(p) = g.running_dsp.raise_stop().poll_ack(ack) { p.pas_shutdown() } // @ok
}
