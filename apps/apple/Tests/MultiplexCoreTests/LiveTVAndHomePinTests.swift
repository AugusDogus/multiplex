import Foundation
import Testing
@testable import MultiplexCore

@Suite("Plex Home PINs and Live TV tuning")
struct LiveTVAndHomePinTests {
    @Test func whatIsOnFollowsTheClockNotTheFetchedFlag() throws {
        func airing(_ key: String, from: Int, to: Int, onAir: Bool) throws -> EpgAiring {
            let json = #"{"ratingKey":"\#(key)","key":"/k","type":"clip","title":"P\#(key)","Media":[{"channelIdentifier":"c1","beginsAt":\#(from),"endsAt":\#(to),"onAir":\#(onAir)}]}"#
            return try #require(EpgAiring(gridItem: try JSONDecoder().decode(MediaItem.self, from: Data(json.utf8))))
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

        let tuned = try await LibraryClient.tune(ctx, Fixtures.server, dvr: dvr, channel: channel)
        #expect(tuned.title == "Evening News")
        #expect(tuned.playable == .live)
        // The session plays through the transcoder; its part's own playlist is a 404 on a real PMS.
        let intent = try PlaybackPlanner.plan(
            identity: Fixtures.identity, server: Fixtures.server, item: tuned, decoder: .avFoundation,
            offsetSeconds: 0, viewport: (width: 1, height: 1), transcodeSession: "s-9"
        )
        guard case let .hls(url, .video, true, 0) = intent else {
            Issue.record("expected live HLS, got \(intent)")
            return
        }
        let query = URLComponents(url: url, resolvingAgainstBaseURL: false)?.queryItems ?? []
        #expect(url.path == "/video/:/transcode/universal/start.m3u8")
        #expect(query.first { $0.name == "path" }?.value == "/livetv/sessions/abc")
        #expect(intent.transcodeSessionID == "s-9")
        #expect(!query.contains { $0.name == "X-Plex-Session-Identifier" })
        // PMS refuses the stream until this same session has asked for a decision.
        let decision = try #require(intent.transcodeDecisionURL)
        #expect(decision.path == "/video/:/transcode/universal/decision")
        #expect(decision.query == url.query)
        #expect(PlaybackIntent.direct(url: url, media: .video, container: "mp4").transcodeDecisionURL == nil)
        let request = try #require(await http.requests.last)
        #expect(request.method == .post)
        #expect(request.url.path == "/livetv/dvrs/7/channels/5.1/tune")
        #expect(request.headers["X-Plex-Token"] == Fixtures.server.accessToken)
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
        let airing = try #require(EpgAiring(gridItem: item))
        func at(_ seconds: Double) -> Date { Date(timeIntervalSince1970: seconds) }
        #expect(airing.progress(at: at(999)) == nil)
        #expect(airing.progress(at: at(2800)) == 0.5)
        #expect(airing.timing(at: at(2800)) == "30m left")
        #expect(airing.progress(at: at(4600)) == nil)
        #expect(!airing.timing(at: at(0)).contains("left"))
    }
}
