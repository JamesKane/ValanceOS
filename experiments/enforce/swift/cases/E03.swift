func give(_ g: consuming Gpu<Off>) {}
public func caseBody(_ g: consuming Grants) {
    let gpu = g.gpu
    let on = gpu.domainOn()
    give(gpu) // @bad
    _ = consume on
}
