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

    @Test func pressingPauseWhileAVideoBuffersPausesIt() {
        #expect(PlaybackStatus.loading.isUnderWay(wantsToPlay: true))
        #expect(!PlaybackStatus.loading.isUnderWay(wantsToPlay: false))
        #expect(PlaybackStatus.playing.isUnderWay(wantsToPlay: true))
        for status in [PlaybackStatus.idle, .paused, .ended, .failed("gone")] {
            #expect(!status.isUnderWay(wantsToPlay: true))
        }
    }

    @Test func aStreamLostTwiceStaysClosedButTheNextTitlesIsReopened() {
        let start = ContinuousClock.now
        var reopening = StreamReopening()
        func lost(_ title: String, after seconds: Int) -> Bool { reopening.reopens(title, at: start + .seconds(seconds)) }
        #expect(lost("1", after: 0))
        #expect(!lost("1", after: 10))
        #expect(lost("2", after: 12))
        #expect(!lost("2", after: 20))
        #expect(lost("2", after: 60))
    }

    @Test func aSilentServerIsToldApartFromASlowOne() {
        let start = ContinuousClock.now
        var starvation = Starvation()
        func isStarved(after seconds: Int, bufferedMs: UInt64?, isWaiting: Bool = true) -> Bool {
            starvation.isStarved(isWaiting: isWaiting, bufferedMs: bufferedMs, at: start + .seconds(seconds))
        }
        #expect(!isStarved(after: 0, bufferedMs: nil))
        #expect(!isStarved(after: 29, bufferedMs: 2_000))
        #expect(!isStarved(after: 58, bufferedMs: 2_000))
        #expect(isStarved(after: 59, bufferedMs: 2_000))
        #expect(!isStarved(after: 60, bufferedMs: 4_000))
        #expect(!isStarved(after: 91, bufferedMs: 4_000, isWaiting: false))
        #expect(!isStarved(after: 92, bufferedMs: 4_000))
        var file = Starvation(patience: Starvation.cutFile)
        let isCut = [0, 4, 5].map { file.isStarved(isWaiting: true, bufferedMs: 6_000, at: start + .seconds($0)) }
        #expect(isCut == [false, false, true])
    }

    @Test func onlyALostServerIsBlamedOnTheConnection() {
        let lost = NSError(domain: NSURLErrorDomain, code: NSURLErrorNetworkConnectionLost)
        let wrapped = NSError(domain: "AVFoundationErrorDomain", code: -11800, userInfo: [NSUnderlyingErrorKey: lost])
        let silent = NSError(domain: NSURLErrorDomain, code: NSURLErrorResourceUnavailable)
        for cause in [lost, wrapped, silent] {
            let message = Problem.stopped(by: cause).message
            #expect(message.contains("lost its connection to your Plex server"))
            #expect(!message.contains("lower quality"))
        }
        let undecodable = NSError(domain: "AVFoundationErrorDomain", code: -11833)
        for cause in [undecodable, nil] {
            #expect(Problem.stopped(by: cause).message.contains("pick a lower quality"))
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

    /// A season list names no streams, so an MKV started from one is converted without subtitles
    /// before the full item says which are on.
    @Test(arguments: ["srt", "pgs"]) @MainActor func aSubtitleFoundAfterATranscodeStartedIsBurnedIn(codec: String) throws {
        let row = try Fixtures.makeTestItem(container: "mkv")
        let full = try Fixtures.makeTestItem(container: "mkv", streams: [
            ["id": 2, "streamType": 2, "codec": "aac", "selected": true],
            ["id": 3, "streamType": 3, "codec": codec, "languageCode": "eng", "selected": true],
        ])
        let session = PlayerTrackSession()
        session.resetForItem(row, hasActiveTranscodeSession: true)
        #expect(session.syncMetadataStreamsIfUnchanged(from: full, expectedGeneration: session.generation))
        #expect(session.selectedSubtitleID == 3)
        func evaluate() -> DirectPlaySubtitleAction {
            session.evaluateSubtitleTracks(
                plexSubtitleStreams: full.subtitleStreams,
                nativeSubtitleTracks: [],
                selectedNativeSubtitleIDs: [],
                hasActiveTranscodeSession: true,
                canTriggerBurnFallback: true
            )
        }
        #expect(evaluate() == .triggerBurnFallback(subtitleID: 3))
        // Once is enough: a server that cannot burn it in is not asked again and again.
        #expect(evaluate() == .none)
    }
}
