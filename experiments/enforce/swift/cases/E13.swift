func onIrq(_ c: borrowing IrqCtx, _ t: borrowing ThreadCtx) {
    sleep(t) // @ok
    sleep(c) // @bad
}
public func caseBody(_ g: consuming Grants) { onIrq(g.irq, g.thread) }
