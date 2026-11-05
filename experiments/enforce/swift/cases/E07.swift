public func caseBody(_ g: consuming Grants) {
    var d = g.dpu4
    let lease = d.power()
    let loan = lease.scanout(g.buf.clean())
    _ = loan.retire() // @ok
    _ = consume loan // @bad
}
