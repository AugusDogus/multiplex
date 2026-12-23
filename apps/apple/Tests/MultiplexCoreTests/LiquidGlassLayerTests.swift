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
        "LibraryView.swift": 1, // header Pin pill
        "LiveAndPhotos.swift": 1, // lightbox Close over the photo
        "MobileShell.swift": 1, // mini player
        "MultiplexRoom.swift": 2, // room panel, notice pill above it
        "MultiplexTV.swift": 1, // mini player
        "MultiplexTransport.swift": 5, // back, quiet play, forward, deck chip, deck circle
        "PlayerViews.swift": 4, // seek indicator, error card, skip pill, Up Next card
        "RootView.swift": 2, // offline mini player, notice banner
        "ServerSwitcher.swift": 2, // server pill, header mark pill
    ]

    @Test func glassAppearsOnlyOnKnownFloatingSites() throws {
        let sites = try Self.count(#"\.multiplexGlass(Button)?\("#)
        #expect(sites == Self.floatingSites)
    }

    /// The tier, HDR and Reduce Transparency gate only holds if nothing goes around it. The one
    /// system style is the friend picker's toolbar confirm button, which is navigation chrome.
    @Test func rawGlassStaysBehindTheGate() throws {
        #expect(try Self.count(#"\.glassEffect\(|GlassEffectContainer\("#) == ["GlassAndLift.swift": 2])
        #expect(try Self.count(#"\.buttonStyle\(\.glass"#) == ["PlayerViews.swift": 1])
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
