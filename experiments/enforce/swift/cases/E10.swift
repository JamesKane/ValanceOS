public func caseBody(_ g: consuming Grants) {
    let v = g.rcsu.fuses().read()
    g.rcsu.pgctrl().write(v) // @ok
    g.rcsu.fuses().write(v) // @bad
}
