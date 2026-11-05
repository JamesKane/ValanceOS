public func caseBody(_ g: consuming Grants) -> UInt32 {
    var d = g.dpu4
    let lease = d.power() // @ok
    let regs = lease.regs() // @ok
    let regs: Regs<4> // @bad
    do { let lease = d.power(); regs = lease.regs() } // @bad
    return regs.status()
}
