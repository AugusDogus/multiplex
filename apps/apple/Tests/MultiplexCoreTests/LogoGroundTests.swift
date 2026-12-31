import Testing
@testable import MultiplexCore

@Suite("What stands behind a channel's logo")
struct LogoGroundTests {
    /// Half drawing in `grey`, half clear.
    private func logo(_ grey: UInt8, clear: Int = 50) -> [UInt8] {
        Array(repeating: [grey, grey, grey, 255], count: 100 - clear).flatMap { $0 } + [UInt8](repeating: 0, count: clear * 4)
    }

    @Test func aDrawingInOneColorGetsTheOppositeGround() {
        #expect(LogoGround(rgba: logo(0)) == .light)
        #expect(LogoGround(rgba: logo(255)) == .dark)
        #expect(LogoGround(rgba: logo(128)) == nil)
    }

    @Test func halfClearEdgesDoNotMakeAWhiteLogoDark() {
        #expect(LogoGround(rgba: [UInt8](repeating: 127, count: 400)) == .dark)
    }

    @Test func aPictureThatFillsItsBoxBringsItsOwnGround() {
        #expect(LogoGround(rgba: logo(0, clear: 0)) == nil)
        #expect(LogoGround(rgba: logo(0, clear: 3)) == nil)
        #expect(LogoGround(rgba: []) == nil)
        #expect(LogoGround(rgba: [UInt8](repeating: 0, count: 400)) == nil)
    }
}
