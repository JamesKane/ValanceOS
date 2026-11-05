public func caseBody(_ g: consuming Grants) {
    g.mbox.setWatermark(Words<32>()) // @ok
    g.mbox.setWatermark(Words<33>()) // @bad
}
