import Foundation
import Testing
@testable import MultiplexCore

@Suite("Plex Home PINs and Live TV tuning")
struct LiveTVAndHomePinTests {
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
              "ratingKey":"live-1","key":"/livetv/sessions/abc","type":"clip","title":"Evening News",
              "Media":[{"onAir":true,"Part":[{"key":"/livetv/sessions/abc/index.m3u8","container":"m3u8"}]}]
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
}
