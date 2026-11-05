public func caseBody(_ g: consuming Grants) -> UInt32 {
    let a = g.gpu.domainOn()
    let b = a.clocksOn() // @ok
    return b.assertReset().releaseReset().enableQchannel(g.rcsu).id() // @ok
    return a.assertReset().releaseReset().enableQchannel(g.rcsu).id() // @bad
}
