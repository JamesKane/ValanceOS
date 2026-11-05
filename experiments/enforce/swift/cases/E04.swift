public func caseBody(_ g: consuming Grants) -> UInt32 {
    let gpu = g.gpu
    return gpu.id() // @bad
    return gpu.domainOn().clocksOn().assertReset().releaseReset().enableQchannel(g.rcsu).id() // @ok
}
