import Foundation
import Testing
@testable import MultiplexCore

/// Playback rules the iPhone, iPad and Apple TV players share.
@Suite("Playback rules")
struct PlaybackRulesTests {
    @Test func seekingBackFromTheEndLeavesTheVideoPaused() {
        #expect(PlaybackStatus.ended.afterSeek == .paused)
        for status in [PlaybackStatus.idle, .loading, .playing, .paused, .failed("gone")] {
            #expect(status.afterSeek == status)
        }
    }

    /// A lower quality picked for a stream says nothing about a file already on the device.
    @Test @MainActor func aDownloadPlaysFromItsFileWhateverQualityTheLastStreamHad() throws {
        let item = try Fixtures.makeTestItem()
        let session = PlayerTrackSession(quality: .p720)
        #expect(session.playsDownloadedFile(isReload: false, hasServer: true))
        session.resetForItem(item, isLocalFile: true)
        #expect(session.quality == .original)
        #expect(session.playsDownloadedFile(isReload: true, hasServer: true))

        // The next stream goes back to what the viewer picked.
        session.reset()
        #expect(session.quality == .p720)
    }

    @Test @MainActor func choosingAQualityDuringADownloadUsesTheServer() async throws {
        let item = try Fixtures.makeTestItem()
        let session = PlayerTrackSession(quality: .p720)
        session.resetForItem(item, isLocalFile: true)
        let change = session.setQuality(
            .p720, for: item, isVideoPresentation: true, serverName: "Home",
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 0, autoplay: true) }
        )
        _ = await change?.value
        #expect(session.quality == .p720)
        #expect(!session.playsDownloadedFile(isReload: true, hasServer: true))
        #expect(session.playsDownloadedFile(isReload: true, hasServer: false))
        session.reset()
        #expect(session.quality == .p720)
    }
}
