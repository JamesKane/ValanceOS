public func caseBody(_ g: consuming Grants) {
    discover(0x1000) { a, qa in
        discover(0x2000) { b, qb in
            a.ring(qa)
            b.ring(qb)
            a.ring(qb) // @bad
        }
    }
}
