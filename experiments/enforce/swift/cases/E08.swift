public func caseBody(_ g: consuming Grants) {
    var d = g.dpu4
    let lease = d.power()
    let b = g.buf.clean()
    b.fill(1)
    let loan = lease.scanout(b)
    b.fill(2) // @bad
    let c = loan.retire()
    c.fill(3)
}
