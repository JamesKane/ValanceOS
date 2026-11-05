struct Good: Wire { var a: UInt32; var b: UInt64 }
struct Bad: Wire { var a: UInt32; var p: UnsafePointer<UInt8>? } // @bad
public func caseBody(_ g: consuming Grants) {
    send(Good(a: 1, b: 2))
    send(Bad(a: 1, p: nil)) // @bad
}
