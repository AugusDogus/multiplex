import Foundation
import Testing

/// Liquid Glass belongs to the floating navigation and overlay layer, never to content and never
/// inside another glass surface. SwiftUI cannot be inspected on Linux, so this pins the source:
/// a new glass site fails here until someone confirms it floats and adds it below.
@Suite("Liquid Glass layer")
struct LiquidGlassLayerTests {
    /// Every floating glass surface, by file.
    static let floatingSites: [String: Int] = [
        "GlassAndLift.swift": 1, // the floating button style itself
        "MobileShell.swift": 2, // mini player, offline banner
        "MultiplexRoom.swift": 2, // room panel, notice pill above it
        "PhotoLightboxView.swift": 1, // Close over the photo
        "PlaybackChrome.swift": 1, // round player buttons
        "PlayerParts.swift": 4, // error card, skip pill (touch and TV), Up Next card
        "PlayerScreen.swift": 4, // seek indicator, 2x badge, play, back and forward
        "RootView.swift": 3, // offline mini player, notice banner
        "ServerNotice.swift": 1, // notice that the server is away
        "TVPanel.swift": 1, // side panel
        "TVPlayerScreen.swift": 1, // sync chip over the video
        "TVShell.swift": 1, // mini player
    ]

    @Test func glassAppearsOnlyOnKnownFloatingSites() throws {
        let sites = try Self.count(#"\.multiplexGlass(Button)?\("#)
        #expect(sites == Self.floatingSites)
    }

    /// The tier, HDR and Reduce Transparency gate only holds if nothing goes around it.
    @Test func rawGlassStaysBehindTheGate() throws {
        #expect(try Self.count(#"\.glassEffect\(|GlassEffectContainer\("#) == ["GlassAndLift.swift": 2])
        #expect(try Self.count(#"\.buttonStyle\(\.glass"#).isEmpty)
    }

    /// Matches of `pattern` per source file, ignoring comment lines and files without any.
    private static func count(_ pattern: String) throws -> [String: Int] {
        let sources = ParityContract.repoRoot.appendingPathComponent("apps/apple/Sources")
        let enumerator = try #require(FileManager.default.enumerator(at: sources, includingPropertiesForKeys: nil))
        let regex = try NSRegularExpression(pattern: pattern)
        var counts: [String: Int] = [:]
        for case let file as URL in enumerator where file.pathExtension == "swift" {
            let code = try String(contentsOf: file, encoding: .utf8)
                .split(separator: "\n")
                .filter { !$0.drop(while: { $0 == " " }).hasPrefix("//") }
                .joined(separator: "\n")
            let matches = regex.numberOfMatches(in: code, range: NSRange(code.startIndex..., in: code))
            if matches > 0 { counts[file.lastPathComponent] = matches }
        }
        return counts
    }
}
