public func caseBody(_ g: consuming Grants) {
    let c = Counter()
    runOn(g.core1, { c.bump() }) // @bad
    runOn(g.core1, { }) // @ok
    c.bump()
}
