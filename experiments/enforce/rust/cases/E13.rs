#![no_std]
#![forbid(unsafe_code)]
use model::*;
fn on_irq(c: &IrqCtx, t: &ThreadCtx) {
    let _ = c; let _ = t;
    sleep(t); // @ok
    sleep(c); // @bad
}
pub fn case(g: Grants) { on_irq(&g.irq, &g.thread) }
