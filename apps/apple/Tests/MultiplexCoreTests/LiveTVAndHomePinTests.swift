import Foundation
import Testing
@testable import MultiplexCore

@Suite("Plex Home PINs and Live TV tuning")
struct LiveTVAndHomePinTests {
    @Test func whatIsOnFollowsTheClockNotTheFetchedFlag() throws {
        func airing(_ key: String, from: Int, to: Int, onAir: Bool) throws -> EpgAiring {
            let json = #"{"ratingKey":"\#(key)","key":"/k","type":"clip","title":"P\#(key)","Media":[{"channelIdentifier":"c1","beginsAt":\#(from),"endsAt":\#(to),"onAir":\#(onAir)}]}"#
            return try #require(EpgAiring.all(gridItem: try JSONDecoder().decode(MediaItem.self, from: Data(json.utf8))).first)
        }
        let guide = [try airing("1", from: 0, to: 1800, onAir: true), try airing("2", from: 1800, to: 3600, onAir: false)]
        #expect(EpgGuide.onNow(guide, at: Date(timeIntervalSince1970: 900)).map(\.title) == ["P1"])
        #expect(EpgGuide.onNow(guide, at: Date(timeIntervalSince1970: 1800)).map(\.title) == ["P2"])
        #expect(EpgGuide.onNow(guide, at: Date(timeIntervalSince1970: 9000)).isEmpty)
    }

    @Test func homePinsAreExactlyFourDigits() {
        #expect(HomePin.normalized("1234") == "1234")
        #expect(HomePin.normalized(" 0042\n") == "0042")
        #expect(HomePin.normalized("123") == nil)
        #expect(HomePin.normalized("12345") == nil)
        #expect(HomePin.normalized("12a4") == nil)
        #expect(HomePin.normalized("１２３４") == nil)
        #expect(HomePin.normalized("") == nil)
    }

    @Test func malformedPinIsRefusedBeforeAnyRequest() async {
        let http = FakeHTTP([:])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        await #expect(throws: PlexError.homePinMalformed) {
            _ = try await PlexHomeClient.switchUser(ctx, token: "root", userUUID: "uuid-kids", pin: "12")
        }
        #expect(await http.requests.isEmpty)
    }

    @Test func wrongPinGetsItsOwnErrorInsteadOfSignInExpired() async {
        for status in [401, 403] {
            let http = FakeHTTP([
                "plex.tv/api/v2/home/users/uuid-kids/switch": FakeHTTP.json(#"{"error":"Supply the correct profile PIN."}"#, status: status),
            ])
            let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
            await #expect(throws: PlexError.homePinRejected(profile: "Kids")) {
                _ = try await PlexHomeClient.switchUser(ctx, token: "root", userUUID: "uuid-kids", pin: "9999", profileName: "Kids")
            }
        }
        let message = PlexError.homePinRejected(profile: "Kids").userFacingMessage
        #expect(message.contains("PIN") && !message.contains("sign in again"))
    }

    @Test func dvrWithoutGuideAndChannelsWithoutTitleDecode() async throws {
        let dvrs = try JSONDecoder().decode([DVR].self, from: Data(#"[{"key":"7","lineup":"lineup://antenna"}]"#.utf8))
        let dvr = try #require(dvrs.first)
        #expect(dvr.epgIdentifier == nil)

        let channels = try JSONDecoder().decode([LiveChannel].self, from: Data(#"""
        [{"identifier":"5.1","callSign":"KQED"},{"key":"9","vcn":"9.1"},{"title":"News","id":"n"}]
        """#.utf8))
        #expect(channels.map(\.id) == ["5.1", "9", "n"])
        #expect(channels.map(\.title) == [nil, nil, "News"])
        #expect(channels.map(\.displayName) == ["KQED", "9.1", "News"])
        #expect(throws: DecodingError.self) {
            _ = try JSONDecoder().decode(LiveChannel.self, from: Data(#"{"thumb":"/t.png"}"#.utf8))
        }

        // No EPG provider: the guide is empty and nothing is requested.
        let http = FakeHTTP([:])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        let airings = try await LibraryClient.guide(ctx, Fixtures.server, dvr: dvr, from: Date(timeIntervalSince1970: 0), to: Date(timeIntervalSince1970: 3600))
        #expect(airings.isEmpty)
        #expect(await http.requests.isEmpty)
    }

    @Test func tuneChannelPostsToTheDvrAndReturnsTheSessionItem() async throws {
        let http = FakeHTTP([
            "10-0-0-2.abc.plex.direct/livetv/dvrs/7/channels/5.1/tune": FakeHTTP.json(#"""
            {"MediaContainer":{"MediaSubscription":[{"MediaGrabOperation":[{"Metadata":{
              "ratingKey":"live-1","key":"/livetv/sessions/abc","type":"episode","title":"Evening News","duration":1800000,
              "Media":[{"id":"384011","container":"mpegts","Part":[{"id":"385307","key":"/livetv/sessions/abc/1/index.m3u8","container":"mpegts",
                "Stream":[{"id":"1648180","streamType":2,"codec":"aac","index":1,"selected":true}]}]}]
            }}]}]}}
            """#),
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        let dvr = DVR(key: "7", epgIdentifier: nil, lineup: "lineup://antenna", devices: nil)
        let channel = LiveChannel(id: "5.1", callSign: "KQED")
        #expect(LibraryClient.tunePath(dvr: dvr, channel: channel) == "/livetv/dvrs/7/channels/5.1/tune")

        let session = try await LibraryClient.tune(ctx, Fixtures.server, dvr: dvr, channel: channel)
        let tuned = session.item
        #expect(tuned.title == "Evening News")
        #expect(tuned.playable == .live)
        // The session plays through the transcoder; its part's own playlist is a 404 on a real PMS.
        let intent = try PlaybackPlanner.plan(
            identity: Fixtures.identity, server: Fixtures.server, item: tuned, decoder: .avFoundation,
            offsetSeconds: 90, viewport: (width: 1, height: 1), transcodeSession: "s-9", tuned: session.id
        )
        guard case let .hls(url, .video, true, 0) = intent else {
            Issue.record("expected live HLS, got \(intent)")
            return
        }
        let query = URLComponents(url: url, resolvingAgainstBaseURL: false)?.queryItems ?? []
        #expect(url.path == "/video/:/transcode/universal/start.m3u8")
        #expect(query.first { $0.name == "path" }?.value == "/livetv/sessions/abc")
        #expect(query.first { $0.name == "offset" }?.value == "0")
        #expect(intent.transcodeSessionID == "s-9")
        // The stream answers only to the identifier the channel was tuned with.
        #expect(query.first { $0.name == "X-Plex-Session-Identifier" }?.value == session.id)
        // PMS refuses the stream until this same session has asked for a decision.
        let decision = try #require(intent.transcodeDecisionURL)
        #expect(decision.path == "/video/:/transcode/universal/decision")
        #expect(decision.query == url.query)
        #expect(PlaybackIntent.direct(url: url, media: .video, container: "mp4").transcodeDecisionURL == nil)
        let request = try #require(await http.requests.last)
        #expect(request.method == .post)
        #expect(request.url.path == "/livetv/dvrs/7/channels/5.1/tune")
        #expect(request.headers["X-Plex-Token"] == Fixtures.server.accessToken)
        #expect(request.headers["X-Plex-Session-Identifier"] == session.id)
    }

    @Test func aSlowTuneIsAskedForOnceMoreUnderTheSameName() async throws {
        let http = FakeHTTP(["10-0-0-2.abc.plex.direct/livetv/dvrs/7/channels/5.1/tune": FakeHTTP.json("", status: 503)])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        let dvr = DVR(key: "7", epgIdentifier: nil, lineup: "lineup://antenna", devices: nil)
        await #expect(throws: PlexError.self) {
            _ = try await LibraryClient.tune(ctx, Fixtures.server, dvr: dvr, channel: LiveChannel(id: "5.1"), id: "s-1")
        }
        #expect(await http.requests.map { $0.headers["X-Plex-Session-Identifier"] } == ["s-1", "s-1"])
    }

    @Test func aChannelThatStopsHandsItsTunerBack() async throws {
        let http = FakeHTTP(["10-0-0-2.abc.plex.direct/:/timeline": FakeHTTP.json("")])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        let item = try JSONDecoder().decode(MediaItem.self, from: Data(#"{"ratingKey":"42","key":"/livetv/sessions/abc","type":"episode","title":"News"}"#.utf8))
        let session = TunedSession(item: item, id: "s-1", server: Fixtures.server)
        try await LibraryClient.timeline(ctx, session: session, state: .stopped, timeMs: 5, durationMs: 10)
        let request = try #require(await http.requests.last)
        let query = URLComponents(url: request.url, resolvingAgainstBaseURL: false)?.queryItems ?? []
        #expect(query.first { $0.name == "key" }?.value == "/livetv/sessions/abc")
        #expect(query.first { $0.name == "state" }?.value == "stopped")
        #expect(request.headers["X-Plex-Session-Identifier"] == "s-1")
    }

    @Test func aRefusedTuneSaysWhatPlexSaid() async throws {
        let http = FakeHTTP([
            "10-0-0-2.abc.plex.direct/livetv/dvrs/7/channels/5.1/tune": FakeHTTP.json(
                #"{"MediaContainer":{"size":0,"message":"Could not tune channel.","status":-1}}"#
            ),
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        let dvr = DVR(key: "7", epgIdentifier: nil, lineup: "lineup://antenna", devices: nil)
        await #expect(throws: PlexError.tuneRefused(channel: "KQED", server: Fixtures.server.name, reason: "Could not tune channel.")) {
            _ = try await LibraryClient.tune(ctx, Fixtures.server, dvr: dvr, channel: LiveChannel(id: "5.1", callSign: "KQED"))
        }
    }

    @Test func programsKnowHowFarAlongTheyAre() throws {
        let item = try JSONDecoder().decode(MediaItem.self, from: Data(#"""
        {"ratingKey":"1","key":"/k","type":"episode","title":"X","Media":[{"id":1,"channelIdentifier":"3","beginsAt":1000,"endsAt":4600,"Part":[]}]}
        """#.utf8))
        let airing = try #require(EpgAiring.all(gridItem: item).first)
        func at(_ seconds: Double) -> Date { Date(timeIntervalSince1970: seconds) }
        #expect(airing.progress(at: at(999)) == nil)
        #expect(airing.progress(at: at(2800)) == 0.5)
        #expect(airing.timing(at: at(2800)) == "30m left")
        #expect(airing.progress(at: at(4600)) == nil)
        #expect(!airing.timing(at: at(0)).contains("left"))
    }

    private func program(_ key: String, on channel: String = "c1", from: Int, to: Int, extra: String = "") throws -> MediaItem {
        try JSONDecoder().decode(MediaItem.self, from: Data(#"{"ratingKey":"\#(key)","key":"/k","type":"episode","title":"P\#(key)"\#(extra),"Media":[{"channelIdentifier":"\#(channel)","beginsAt":\#(from),"endsAt":\#(to)}]}"#.utf8))
    }

    private func at(_ seconds: Int) -> Date { Date(timeIntervalSince1970: TimeInterval(seconds)) }

    @Test func timeLeftComesFromTheGuideNotTheTunedSession() throws {
        // A tune opens a five-minute window of its own, under another rating key.
        let guide = EpgAiring.all(gridItem: try program("guide", from: 1000, to: 2280, extra: #","grandparentTitle":"Show","parentIndex":3,"index":4"#))
        let tuned = try program("99", from: 1456, to: 1756)
        let now = at(1456)
        let on = try #require(EpgGuide.airing(on: "c1", at: now, in: guide))
        #expect(on.remainingMs(at: now) == 824_000)
        #expect(EpgGuide.airing(on: "c2", at: now, in: guide) == nil)
        // The show ends on the dot, and the next one has the screen.
        #expect(EpgGuide.airing(on: "c1", at: at(2280), in: guide) == nil)

        let channel = LiveChannel(id: "c1", title: "Sitcoms", vcn: "2")
        let live = LiveTitle(channel: channel, program: on.item, tuned: tuned)
        #expect(live.title == "Show")
        #expect(live.detail == ["2 Sitcoms", on.item.episodeCode, "Pguide"].compactMap { $0 }.joined(separator: " · "))
        #expect(LiveTitle(channel: channel, program: nil, tuned: tuned).title == "P99")
        let unknown = try JSONDecoder().decode(MediaItem.self, from: Data(#"{"ratingKey":"1","key":"/k","type":"clip","title":"Unknown Airing"}"#.utf8))
        #expect(LiveTitle(channel: channel, program: nil, tuned: unknown) == LiveTitle(channel: channel, program: nil, tuned: nil))
        #expect(LiveTitle(channel: channel, program: nil, tuned: unknown).title == "2 Sitcoms")
    }

    @Test func aListingWithoutRealTimesClaimsNoTimeLeft() throws {
        // A channel without a guide can be one listing that lasts two years.
        let filler = try #require(EpgAiring.all(gridItem: try program("1", from: 0, to: 62_000_000)).first)
        let guessed = try #require(EpgAiring.all(
            onNowItem: try JSONDecoder().decode(MediaItem.self, from: Data(#"{"ratingKey":"2","key":"/k","type":"clip","title":"Late","Media":[{"channelIdentifier":"c1"}]}"#.utf8)),
            fallbackStart: at(0), fallbackEnd: at(14_400)
        ).first)
        for airing in [filler, guessed] {
            #expect(airing.isOn(at: at(600)))
            #expect(airing.progress(at: at(600)) == nil)
            #expect(airing.remainingMs(at: at(600)) == nil)
            #expect(airing.timing(at: at(600)) == "On now")
        }
    }

    @Test func aRefreshKeepsProgramsThatJustEnded() throws {
        func airing(_ key: String, on channel: String = "c1", _ from: Int, _ to: Int) throws -> EpgAiring {
            try #require(EpgAiring.all(gridItem: try program(key, on: channel, from: from, to: to)).first)
        }
        let known = [try airing("old", 0, 1000), try airing("a", 1000, 2700), try airing("b", 2700, 4000), try airing("x", on: "c2", 1800, 2600)]
        let fresh = [try airing("b2", 2700, 4100)]
        // The window opens at 1800 and it is 2800: `a` is over but still on screen, `old` is not.
        let guide = EpgGuide.refreshed(known, with: fresh, from: at(1800), at: at(2800))
        #expect(Set(guide.map(\.title)) == ["Pa", "Px", "Pb2"])
        // The kept one keeps its own times.
        #expect(guide.first { $0.title == "Pa" }?.endsAt == at(2700))
        // A corrected listing replaces the one it overlaps.
        #expect(EpgGuide.refreshed(known, with: [try airing("a2", 1000, 2700)], from: at(1800), at: at(2800)).map(\.title).sorted() == ["Pa2", "Px"])
    }

    @Test func oneProgramCanAirOnSeveralChannels() throws {
        let item = try JSONDecoder().decode(MediaItem.self, from: Data(#"""
        {"ratingKey":"1","key":"/k","type":"episode","title":"News","Media":[
          {"channelIdentifier":"c1","beginsAt":0,"endsAt":100},{"channelIdentifier":"c2","beginsAt":100,"endsAt":200},{"channelIdentifier":"c2","beginsAt":300,"endsAt":300}]}
        """#.utf8))
        #expect(EpgAiring.all(gridItem: item).map(\.channelIdentifier) == ["c1", "c2"])
    }

    @Test func everyDvrIsListedAndOneThatFailsHidesOnlyItself() async throws {
        let host = "10-0-0-2.abc.plex.direct"
        func grid(_ title: String, _ channel: String) -> String {
            #"{"MediaContainer":{"Metadata":[{"ratingKey":"\#(title)","key":"/k","type":"episode","title":"\#(title)","Media":[{"channelIdentifier":"\#(channel)","beginsAt":0,"endsAt":100}]}]}}"#
        }
        let http = FakeHTTP([
            "\(host)/livetv/dvrs": FakeHTTP.json(#"{"MediaContainer":{"Dvr":[{"key":"1","lineup":"a","epgIdentifier":"epg:1"},{"key":"2","lineup":"a","epgIdentifier":"epg:2"}]}}"#),
            "\(host)/livetv/epg/channels": FakeHTTP.json(#"{"MediaContainer":{"Channel":[{"key":"5"}]}}"#),
            "\(host)/epg:1/grid": FakeHTTP.json(grid("First", "5")),
            "\(host)/epg:2/grid": FakeHTTP.json(grid("Second", "5")),
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        let lineup = try #require(try await LibraryClient.lineup(ctx, Fixtures.server))
        #expect(lineup.dvrs.map(\.key) == ["1", "2"])
        // Both call a channel 5: it is the first one's, and so is its guide.
        #expect(lineup.channels.map(\.id) == ["5"])
        #expect(lineup.dvr(for: "5")?.key == "1")
        #expect(try await LibraryClient.guide(ctx, Fixtures.server, lineup: lineup, from: at(0), to: at(100)).map(\.title) == ["First"])

        let broken = FakeHTTP([
            "\(host)/epg:1/grid": FakeHTTP.json("", status: 500),
            "\(host)/epg:2/grid": FakeHTTP.json(grid("Second", "6")),
        ])
        let both = LiveTVLineup([(lineup.dvrs[0], [LiveChannel(id: "5")]), (lineup.dvrs[1], [LiveChannel(id: "6")])])
        let brokenContext = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: broken)
        #expect(try await LibraryClient.guide(brokenContext, Fixtures.server, lineup: both, from: at(0), to: at(100)).map(\.title) == ["Second"])
    }

    @Test func artworkTheServerKeepsComesBeforeAGuidesOwn() throws {
        let icon = "http://192.0.2.1/icon.png"
        let airing = try #require(EpgAiring.all(gridItem: try program("1", from: 0, to: 100, extra: #","thumb":"\#(icon)","grandparentThumb":"/library/metadata/9/thumb/1""#)).first)
        #expect(airing.artworkPaths.first == "/library/metadata/9/thumb/1")
        #expect(airing.artworkPaths.last == icon)
    }

    @Test func audioIsNamedByItsLanguageOnlyWhenKnown() {
        #expect(MediaStream(id: 1, streamType: 2, codec: "aac", languageCode: "eng").label == "English · AAC")
        #expect(MediaStream(id: 1, streamType: 2, codec: "aac").label == "AAC")
        #expect(MediaStream(id: 1, streamType: 2, codec: "aac", languageCode: "und").label == "AAC")
    }
}

@Suite("Skipping on a channel")
struct LiveReachTests {
    private func reach(oldestMs: UInt64 = 0, playedMs: UInt64) -> LiveReach {
        var reach = LiveReach()
        reach.oldestMs = oldestMs
        reach.played(behindMs: playedMs)
        return reach
    }

    @Test("goes back to what the server still has, and forward as near to live as it played")
    func bounds() {
        let reach = reach(oldestMs: 5_000, playedMs: 2_000)
        #expect(reach.skipped(from: 60_000, behindMs: 2_000, back: true, stepMs: 10_000) == 50_000)
        #expect(reach.skipped(from: 12_000, behindMs: 50_000, back: true, stepMs: 10_000) == 5_000)
        #expect(reach.skipped(from: 6_000, behindMs: 56_000, back: true, stepMs: 10_000) == nil)
        #expect(reach.skipped(from: 60_000, behindMs: 30_000, back: false, stepMs: 10_000) == 70_000)
        #expect(reach.skipped(from: 60_000, behindMs: 8_000, back: false, stepMs: 10_000) == 66_000)
        #expect(reach.skipped(from: 60_000, behindMs: 3_000, back: false, stepMs: 10_000) == nil)
    }

    @Test("a channel that has not played has no live to go to, and never skips onto its very end")
    func unplayed() {
        #expect(LiveReach().skipped(from: 0, behindMs: 90_000, back: false, stepMs: 10_000) == nil)
        #expect(reach(playedMs: 0).nearestMs == 1_000)
        var closer = reach(playedMs: 9_000)
        closer.played(behindMs: 4_000)
        closer.played(behindMs: 60_000)
        #expect(closer.nearestMs == 4_000)
    }
}
