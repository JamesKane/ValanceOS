public func caseBody(_ g: consuming Grants) {
    let s = g.stream4
    var d = g.dpu4
    d.bind(s)
    d.bind(s) // @bad
}
