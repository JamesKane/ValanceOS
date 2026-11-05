public func caseBody(_ g: consuming Grants) {
    g.rcsu.pgctrl().write(1) // @ok
    unsafe UnsafeMutablePointer<UInt32>(bitPattern: 0x1500_0218)!.pointee = 1 // @bad
}
