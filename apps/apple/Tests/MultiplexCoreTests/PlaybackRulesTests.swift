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
        var recovery = StreamRecovery()
        func next(_ title: String, after seconds: Int, _ kind: StreamLoss.Kind = .brokeOff) -> StreamRecovery.Step {
            recovery.lost(title, at: start + .seconds(seconds))
            return recovery.next(kind, answers: true, at: start + .seconds(seconds))
        }
        #expect(next("1", after: 0) == .reopen(after: .zero))
        #expect(next("1", after: 10) == .giveUp)
        #expect(next("2", after: 12) == .reopen(after: .zero))
        #expect(next("2", after: 20) == .giveUp)
        #expect(next("2", after: 60) == .reopen(after: .zero))
        // A file this device cannot play is said to be one at once, and a slow server is left alone.
        #expect(next("3", after: 60, .neverOpened) == .giveUp)
        #expect(next("4", after: 60, .silent) == .carryOn)
    }

    @Test func aServerThatIsAwayIsWaitedForTenMinutes() {
        let start = ContinuousClock.now
        var recovery = StreamRecovery()
        recovery.lost("1", at: start)
        for seconds in [0, 3, 300, 599] {
            #expect(recovery.next(.brokeOff, answers: false, at: start + .seconds(seconds)) == .wait(.seconds(3)))
        }
        #expect(recovery.next(.brokeOff, answers: false, at: start + .seconds(600)) == .giveUp)
        // Somebody who is back after that still sees it go on.
        #expect(recovery.next(.brokeOff, answers: true, at: start + .seconds(900)) == .reopen(after: .zero))
    }

    @Test func aServerThatIsBackGetsAFewTriesToMakeAStream() {
        let start = ContinuousClock.now
        var recovery = StreamRecovery()
        recovery.lost("1", at: start)
        #expect(recovery.next(.silent, answers: false, at: start) == .wait(.seconds(3)))
        #expect(recovery.next(.silent, answers: true, at: start + .seconds(3)) == .reopen(after: .zero))
        for (seconds, pause) in [(5, 3), (10, 6), (20, 9)] {
            recovery.lost("1", at: start + .seconds(seconds))
            #expect(recovery.next(.neverOpened, answers: true, at: start + .seconds(seconds)) == .reopen(after: .seconds(pause)))
        }
        recovery.lost("1", at: start + .seconds(30))
        #expect(recovery.next(.neverOpened, answers: true, at: start + .seconds(30)) == .giveUp)
    }

    @Test func aStreamThatEndsWellBeforeTheTitleBrokeOff() {
        #expect(WatchRule.endsEarly(positionMs: 94_000, durationMs: 100_000))
        #expect(!WatchRule.endsEarly(positionMs: 96_000, durationMs: 100_000))
        #expect(WatchRule.reached(positionMs: 94_000, durationMs: 100_000, ended: true) == 94_000)
        #expect(WatchRule.reached(positionMs: 96_000, durationMs: 100_000, ended: true) == 100_000)
    }

    @Test func aServerThatIsStartingDoesNotCountAsBack() async {
        func check(identity: Int, libraries: Int) async -> ReachWhy? {
            let host = Fixtures.server.uri.host ?? ""
            let http = FakeHTTP([
                "\(host)/identity": FakeHTTP.json(#"{"MediaContainer":{"machineIdentifier":"\#(Fixtures.server.machineIdentifier)"}}"#, status: identity),
                "\(host)/library/sections": FakeHTTP.json("{}", status: libraries),
            ])
            return await Discovery.check(PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http), Fixtures.server)
        }
        #expect(await check(identity: 200, libraries: 200) == nil)
        #expect(await check(identity: 503, libraries: 503) == .serverError)
        #expect(await check(identity: 200, libraries: 503) == .serverError)
        // It refuses this viewer, and is there.
        #expect(await check(identity: 200, libraries: 401) == nil)
        let nobody = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: FakeHTTP([:]))
        #expect(await Discovery.check(nobody, Fixtures.server) == .server)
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
            #expect(message == "Playback stopped because the server no longer answers.")
        }
        let undecodable = NSError(domain: "AVFoundationErrorDomain", code: -11833)
        for cause in [undecodable, nil] {
            #expect(Problem.stopped(by: cause).message.contains("a lower quality"))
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

    @Test func aSubtitleTheServerDrawsInNamesOnlyWhatItCosts() throws {
        func note(
            _ codec: String = "dca", channels: Int? = 6, curve: String? = "smpte2084",
            playsHDR: Bool = true, platform: String = "iOS"
        ) throws -> String? {
            var video: [String: Any] = ["id": 1, "streamType": 1, "codec": "hevc"]
            if let curve { video["colorTrc"] = curve }
            var audio: [String: Any] = ["id": 2, "streamType": 2, "codec": codec]
            if let channels { audio["channels"] = channels }
            let streams = try #require(try Fixtures.makeTestItem(streams: [video, audio]).firstPart?.part.streams)
            return SubtitleLoss.note(video: streams.first, audio: streams.last, playsHDR: playsHDR, platform: platform)
        }
        func lose(_ what: String) -> String { "Your server draws these into the picture, so you lose \(what)." }
        #expect(try note() == lose("HDR and surround sound"))
        #expect(try note(channels: 2, curve: "arib-std-b67") == lose("HDR"))
        #expect(try note(curve: "bt709") == lose("surround sound"))
        #expect(try note(playsHDR: false) == lose("surround sound"))
        #expect(try note(channels: 2, curve: nil) == nil)
        #expect(try note(channels: nil, curve: nil) == nil)
        // Plex passes AAC on with all its channels, and makes surround sound for an Apple TV.
        #expect(try note("aac", curve: nil) == nil)
        #expect(try note(platform: "tvOS") == lose("HDR"))
        #expect(try note(curve: nil, platform: "tvOS") == nil)
    }

    @Test func aSubtitleCostsNothingWhereTheVideoIsEncodedAnyway() throws {
        func costs(
            container: String = "mkv", video: String = "hevc", curve: String = "smpte2084",
            playsHDR: Bool = true, quality: PlaybackQuality = .original, isBurning: Bool = true, remuxesAudio: Bool = false
        ) throws -> Bool {
            let item = try Fixtures.makeTestItem(container: container, videoCodec: video, audioCodec: "eac3", streams: [
                ["id": 1, "streamType": 1, "codec": video, "colorTrc": curve], ["id": 2, "streamType": 2, "codec": "eac3", "channels": 6],
            ])
            return PlaybackPlanner.encodesForSubtitle(
                item, decoder: .avFoundation(playsHDR: playsHDR), quality: quality, isBurning: isBurning, selectedAudio: nil, forceHLSAudioRemux: remuxesAudio
            )
        }
        #expect(try costs())
        #expect(try costs(container: "mp4"))
        #expect(try costs(container: "mp4", video: "av1"), "a file that plays as it is")
        #expect(try !costs(isBurning: false))
        #expect(try !costs(quality: .p1080))
        #expect(try !costs(video: "mpeg2video"))
        #expect(try !costs(container: "mp4", video: "av1", remuxesAudio: true), "HLS cannot carry it")
        #expect(try !costs(playsHDR: false), "AVPlayer refuses HDR on this display, so the server converts it anyway")
        #expect(try costs(curve: "bt709", playsHDR: false))
    }
}
