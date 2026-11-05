public func caseBody(_ g: consuming Grants) {
    var d = g.dpu4
    let lease = d.power()
    let loan = lease.scanout(g.buf) // @bad
    let loan = lease.scanout(g.buf.clean()) // @ok
    _ = loan.retire()
}
