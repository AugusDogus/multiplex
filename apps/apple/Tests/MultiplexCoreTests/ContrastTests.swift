import Testing
@testable import MultiplexCore

@Suite("Words over a picture")
struct ContrastTests {
    /// The page's grey and the quieter words of the dark palette.
    private let ground = 10.0 / 255
    private let quiet = 184.0 / 255

    @Test func quietWordsReadOverPlainWhite() {
        let dimming = Contrast.dimming(ground: ground, wordOpacity: quiet)
        #expect(Contrast.ratio(ground: ground, dimming: dimming, wordOpacity: quiet) >= 4.5)
        #expect(Contrast.ratio(ground: ground, dimming: dimming, wordOpacity: 1) >= 4.5)
        // No darker than it has to be.
        #expect(Contrast.ratio(ground: ground, dimming: dimming - 0.02, wordOpacity: quiet) < 4.5)
        #expect((0.6..<0.75).contains(dimming))
    }

    @Test func theRatioIsThatOfTheGuidelines() {
        #expect(abs(Contrast.ratio(ground: 0, dimming: 1, wordOpacity: 1) - 21) < 0.001)
        #expect(abs(Contrast.ratio(ground: 0, dimming: 0, wordOpacity: 1) - 1) < 0.001)
    }
}
