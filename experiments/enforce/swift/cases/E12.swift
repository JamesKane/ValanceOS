public func caseBody(_ g: consuming Grants) {
    var d = g.dpu4
    d.bind(g.stream4) // @ok
    d.bind(g.stream3) // @bad
}
