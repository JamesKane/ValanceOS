// No compile-time evaluation to assert with: #assert is refused by the
// production compiler. A macro could do this on syntax, outside the language.
public func caseBody(_ g: consuming Grants) {
    let machine = [
        Win(0x1401_0000, 0x2_0000), // DPU0
        Win(0x1408_0000, 0x2_0000), // DPU1
        Win(0x1409_0000, 0x2_0000), // @bad
    ]
    _ = machine
}
