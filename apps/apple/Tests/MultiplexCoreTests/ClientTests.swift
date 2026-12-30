import Foundation
import Testing
@testable import MultiplexCore

@Suite("Plex PIN auth")
struct AuthTests {
    @Test func pinStatusIsDeterministic() {
        let now = Date(timeIntervalSince1970: 1_700_000_000)
        let pending = Pin(id: 1, code: "ABCD", authToken: nil, expiresAt: "2023-11-14T22:13:20Z")
        #expect(pending.status(at: now.addingTimeInterval(-1)) == .pending)
        #expect(pending.status(at: now) == .expired)
        let claimed = Pin(id: 1, code: "ABCD", authToken: "tok", expiresAt: "2000-01-01T00:00:00Z")
        #expect(claimed.status(at: now) == .claimed(token: "tok"))
        #expect(Pin(id: 1, code: "A", authToken: "", expiresAt: nil).status(at: now) == .pending)
    }

    @Test func pinFlowCreatesPollsAndSignsIn() async throws {
        let http = FakeHTTP([
            "plex.tv/api/v2/pins": FakeHTTP.json(#"{"id":42,"code":"WXYZ","authToken":null,"expiresAt":"2999-01-01T00:00:00Z"}"#),
            "plex.tv/api/v2/pins/42": FakeHTTP.json(#"{"id":42,"code":"WXYZ","authToken":"user-token","expiresAt":"2999-01-01T00:00:00Z"}"#),
            "plex.tv/api/v2/user": FakeHTTP.json(#"{"id":7,"uuid":"u","username":"augie","title":"Augie"}"#),
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        let pin = try await PlexAuth.createPin(ctx)
        #expect(pin.code == "WXYZ")
        let token = try await PlexAuth.waitForToken(ctx, pin: pin, interval: .milliseconds(1))
        let session = try await PlexAuth.signIn(ctx, token: token)
        #expect(session.user.username == "augie")

        let requests = await http.requests
        #expect(requests.first?.method == .post)
        #expect(requests.first?.url.query == "strong=false")
        #expect(requests.first?.headers["X-Plex-Client-Identifier"] == "test-client")
        #expect(requests.last?.headers["X-Plex-Token"] == "user-token")
    }

    @Test func expiredPinFailsWithRecoveryMessage() async {
        let http = FakeHTTP([
            "plex.tv/api/v2/pins/9": FakeHTTP.json(#"{"id":9,"code":"OLD1","authToken":null,"expiresAt":"2000-01-01T00:00:00Z"}"#),
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        let pin = Pin(id: 9, code: "OLD1", authToken: nil, expiresAt: nil)
        await #expect(throws: PlexError.pinExpired(pinID: 9, code: "OLD1")) {
            try await PlexAuth.waitForToken(ctx, pin: pin, interval: .milliseconds(1))
        }
        #expect(PlexError.pinExpired(pinID: 9, code: "OLD1").description.contains("plex.tv/link"))
    }
}

@Suite("Discovery")
struct DiscoveryTests {
    static func connection(_ uri: String, local: Bool, relay: Bool = false, ipv6: Bool = false) -> ServerConnection {
        let scheme = uri.hasPrefix("https://") ? "https" : "http"
        return ServerConnection(scheme: scheme, address: "a", port: 32400, uri: uri, local: local, relay: relay, ipv6: ipv6)
    }

    static let resource = ServerResource(
        name: "Home",
        clientIdentifier: "machine-1",
        accessToken: "server-token",
        connections: [
            connection("https://relay.plex.direct:8443", local: false, relay: true),
            connection("http://10.0.0.2:32400", local: true),
            connection("https://remote.plex.direct:32400", local: false),
            connection("https://v6.plex.direct:32400", local: true, ipv6: true),
            connection("https://lan.plex.direct:32400", local: true),
        ]
    )

    @Test func ranksHTTPSFirstAndRefusesHTTPOnLivePlex() {
        let ranked = Discovery.candidates(for: Self.resource, policy: .httpsOnly)
        #expect(ranked == [
            .attempt(Self.connection("https://lan.plex.direct:32400", local: true)),
            .attempt(Self.connection("https://v6.plex.direct:32400", local: true, ipv6: true)),
            .attempt(Self.connection("https://remote.plex.direct:32400", local: false)),
            .attempt(Self.connection("https://relay.plex.direct:8443", local: false, relay: true)),
            .refused(uri: "http://10.0.0.2:32400", reason: "refused: plain HTTP is only allowed against the local emulator"),
        ])
    }

    @Test func emulatorMayUseExplicitLANHTTPUnlessServerRequiresHTTPS() {
        let lan = Self.connection("http://127.0.0.1:8787", local: true)
        let open = ServerResource(name: "Emu", clientIdentifier: "m", connections: [lan])
        #expect(Discovery.candidates(for: open, policy: .allowExplicitLANHTTP) == [.attempt(lan)])
        let strict = ServerResource(name: "Emu", clientIdentifier: "m", httpsRequired: true, connections: [lan])
        #expect(Discovery.candidates(for: strict, policy: .allowExplicitLANHTTP) == [.refused(uri: lan.uri, reason: "refused: server requires HTTPS")])
    }

    @Test func verifyRejectsMismatchedMachineAndHTTPDowngrade() throws {
        let https = Self.connection("https://lan.plex.direct:32400", local: true)
        #expect(throws: PlexError.machineIdentifierMismatch(expected: "machine-1", actual: "other")) {
            try Discovery.verify(resource: Self.resource, connection: https, observedMachineIdentifier: "other", policy: .httpsOnly, fallbackToken: "t")
        }
        let http = Self.connection("http://10.0.0.2:32400", local: true)
        #expect(throws: PlexError.insecureSchemeRejected(uri: http.uri)) {
            try Discovery.verify(resource: Self.resource, connection: http, observedMachineIdentifier: "machine-1", policy: .httpsOnly, fallbackToken: "t")
        }
        let verified = try Discovery.verify(resource: Self.resource, connection: https, observedMachineIdentifier: "machine-1", policy: .httpsOnly, fallbackToken: "t")
        #expect(verified.accessToken == "server-token")
    }

    @Test func connectSkipsImpostorAndVerifiesNextCandidate() async throws {
        let http = FakeHTTP([
            "lan.plex.direct/identity": FakeHTTP.json(#"{"MediaContainer":{"machineIdentifier":"impostor"}}"#),
            "v6.plex.direct/identity": FakeHTTP.json("", status: 503),
            "remote.plex.direct/identity": FakeHTTP.json(#"{"MediaContainer":{"machineIdentifier":"machine-1"}}"#),
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        let server = try await Discovery.connect(ctx, resource: Self.resource, token: "user-token")
        #expect(server.uri.absoluteString == "https://remote.plex.direct:32400")
        #expect(await http.requests.allSatisfy { $0.url.scheme == "https" })
    }

    @Test func unreachableServerReportsEveryAttempt() async {
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: FakeHTTP([:]))
        do throws(PlexError) {
            _ = try await Discovery.connect(ctx, resource: Self.resource, token: "t")
            Issue.record("expected serverUnreachable")
        } catch let .serverUnreachable(_, machine, attempts) {
            #expect(machine == "machine-1")
            #expect(attempts.count == 5)
        } catch {
            Issue.record("unexpected \(error)")
        }
    }

    @Test func surveySortsServersByWhetherTheyAnswerWithOwnedFirst() async throws {
        let http = FakeHTTP([
            "plex.tv/api/v2/resources": FakeHTTP.json(#"""
            [
              {"name":"Friend Server","product":"Plex Media Server","provides":"server","clientIdentifier":"m-shared","owned":false,"connections":[{"protocol":"https","address":"a","port":32400,"uri":"https://shared.plex.direct:32400","local":false,"relay":false}]},
              {"name":"Offline Owned","product":"Plex Media Server","provides":"server","clientIdentifier":"m-down","owned":true,"connections":[{"protocol":"https","address":"b","port":32400,"uri":"https://down.plex.direct:32400","local":true,"relay":false}]},
              {"name":"Augie's Haus","product":"Plex Media Server","provides":"server","clientIdentifier":"m-home","owned":true,"connections":[{"protocol":"https","address":"c","port":32400,"uri":"https://home.plex.direct:32400","local":true,"relay":false}]}
            ]
            """#),
            "shared.plex.direct/identity": FakeHTTP.json(#"{"MediaContainer":{"machineIdentifier":"m-shared"}}"#),
            "home.plex.direct/identity": FakeHTTP.json(#"{"MediaContainer":{"machineIdentifier":"m-home"}}"#),
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        let survey = try await Discovery.survey(ctx, token: "user-token")
        #expect(survey.verified.map(\.machineIdentifier) == ["m-home", "m-shared"])
        #expect(survey.verified.map(\.owned) == [true, false])
        #expect(survey.unreachable.map(\.machineIdentifier) == ["m-down"])
    }

    @Test func surveyThrowsWhenTheAccountHasNoServer() async {
        let empty = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: FakeHTTP([
            "plex.tv/api/v2/resources": FakeHTTP.json("[]"),
        ]))
        await #expect(throws: PlexError.noServerFound) {
            try await Discovery.survey(empty, token: "t")
        }
    }
}

@Suite("Playback planner")
struct PlaybackTests {
    func query(_ url: URL) -> [String: String] {
        let items = URLComponents(url: url, resolvingAgainstBaseURL: false)?.queryItems ?? []
        return Dictionary(items.map { ($0.name, $0.value ?? "") }, uniquingKeysWith: { _, last in last })
    }

    @Test func incompatibleVideoTranscodesWithWaitForSegments() throws {
        let item = try Fixtures.item(type: "movie", container: "mkv", videoCodec: "hevc", audioCodec: "dca", width: 3840)
        let intent = try PlaybackPlanner.plan(identity: Fixtures.identity, server: Fixtures.server, item: item, decoder: .avFoundation, offsetSeconds: 90, viewport: (1920, 1080))
        guard case let .hls(url, media, live, start) = intent else {
            Issue.record("expected HLS, got \(intent)")
            return
        }
        #expect(url.path == "/video/:/transcode/universal/start.m3u8")
        #expect(query(url)["waitForSegments"] == "1")
        #expect(query(url)["path"] == "/library/metadata/1")
        #expect(query(url)["offset"] == "90.0")
        #expect(query(url)["subtitles"] == "none")
        #expect(query(url)["subtitleSize"] == nil)
        #expect(query(url)["X-Plex-Token"] == "server-token")
        #expect(media == .video && !live && start == 90)
    }

    @Test func playbackQualityForcesHLSTranscodeWithZeroOffsetAndBitrateCaps() throws {
        let item = try Fixtures.item(type: "movie", container: "mp4", videoCodec: "h264", audioCodec: "aac", width: 1920)

        let p720 = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: item,
            decoder: .avFoundation,
            offsetSeconds: 245,
            viewport: (1920, 1080),
            quality: .p720
        )
        guard case let .hls(url720, media, live, start) = p720 else {
            Issue.record("expected HLS transcode for 720p, got \(p720)")
            return
        }
        #expect(media == .video && !live && start == 245)
        let q720 = query(url720)
        #expect(q720["offset"] == "245.0")
        #expect(q720["directStream"] == "0")
        #expect(q720["directPlay"] == "0")
        #expect(q720["maxVideoBitrate"] == "4000")
        #expect(q720["videoQuality"] == "100")
        #expect(q720["videoResolution"] == "1280x720")
        #expect(q720["waitForSegments"] == "1")
        #expect(q720["subtitles"] == "none")
        #expect(q720["subtitleSize"] == nil)

        let macIdentity = ClientIdentity(clientIdentifier: "mac-test", platform: "macOS", device: "Mac")
        let macPlan = try PlaybackPlanner.plan(
            identity: macIdentity,
            server: Fixtures.server,
            item: item,
            decoder: .avFoundation,
            offsetSeconds: 0,
            viewport: (1920, 1080),
            quality: .p720
        )
        guard case let .hls(macURL, _, _, _) = macPlan else {
            Issue.record("expected HLS transcode on macOS, got \(macPlan)")
            return
        }
        #expect(query(macURL)["X-Plex-Platform"] == "Web")
        #expect(query(macURL)["videoQuality"] == "100")

        let burned = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: item,
            decoder: .avFoundation,
            offsetSeconds: 60,
            viewport: (1920, 1080),
            quality: .p1080,
            burnSubtitles: true
        )
        guard case let .hls(urlBurn, _, _, burnStart) = burned else {
            Issue.record("expected HLS transcode when burning subtitles, got \(burned)")
            return
        }
        #expect(burnStart == 60)
        let qBurn = query(urlBurn)
        #expect(qBurn["offset"] == "60.0")
        #expect(qBurn["maxVideoBitrate"] == "12000")
        #expect(qBurn["videoResolution"] == "1920x1080")
        #expect(qBurn["subtitles"] == "burn")
        #expect(qBurn["subtitleSize"] == "100")
        #expect(burned.transcodeSessionID != nil)
    }

    @Test func forcedTranscodeEmitsExplicitSubtitlesNoneAndFreshSessionUUIDs() throws {
        let item = try Fixtures.item(type: "movie", container: "mp4", videoCodec: "h264", audioCodec: "aac", width: 1920)

        let first = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: item,
            decoder: .avFoundation,
            offsetSeconds: 42,
            viewport: (1920, 1080),
            forceTranscode: true
        )
        let second = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: item,
            decoder: .avFoundation,
            offsetSeconds: 42,
            viewport: (1920, 1080),
            forceTranscode: true
        )

        guard case let .hls(url1, media1, live1, start1) = first,
              case let .hls(url2, _, _, _) = second else {
            Issue.record("expected forced HLS transcode intents")
            return
        }
        #expect(media1 == .video && !live1 && start1 == 42)
        let q1 = query(url1)
        let q2 = query(url2)
        #expect(q1["subtitles"] == "none")
        #expect(q1["subtitleSize"] == nil)
        #expect(q1["directPlay"] == "0")
        #expect(q1["directStream"] == "0")
        #expect(q1["offset"] == "42.0")
        let session1 = try #require(first.transcodeSessionID)
        let session2 = try #require(second.transcodeSessionID)
        #expect(UUID(uuidString: session1) != nil)
        #expect(UUID(uuidString: session2) != nil)
        #expect(session1 != session2)
        #expect(q1["session"] == session1)
        #expect(q1["X-Plex-Session-Identifier"] == nil, "progress reports have no such name either")
        #expect(q2["session"] == session2)
    }

    @Test func audioRemuxUsesDirectStreamAndClearingSubtitleBurnRestoresDirectPlay() throws {
        let item = try Fixtures.item(type: "movie", container: "mp4", videoCodec: "h264", audioCodec: "aac", width: 1920)

        // 1. Audio-only HLS remux keeps `directStream=1` so video is stream-copied without re-encoding.
        let audioRemux = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: item,
            decoder: .avFoundation,
            offsetSeconds: 75,
            viewport: (1920, 1080),
            forceHLSAudioRemux: true
        )
        guard case let .hls(remuxURL, remuxMedia, remuxLive, remuxStart) = audioRemux else {
            Issue.record("expected HLS audio remux, got \(audioRemux)")
            return
        }
        #expect(remuxMedia == .video && !remuxLive && remuxStart == 75)
        let qRemux = query(remuxURL)
        #expect(qRemux["directPlay"] == "0")
        #expect(qRemux["directStream"] == "1")
        #expect(qRemux["subtitles"] == "none")
        #expect(qRemux["subtitleSize"] == nil)
        #expect(qRemux["offset"] == "75.0")

        // 2. Subtitle burn requires full video transcode (`directPlay=0&directStream=0&subtitles=burn&subtitleSize=100`).
        let burned = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: item,
            decoder: .avFoundation,
            offsetSeconds: 80,
            viewport: (1920, 1080),
            burnSubtitles: true,
            subtitleMode: .burn
        )
        guard case let .hls(burnURL, _, _, burnStart) = burned else {
            Issue.record("expected HLS subtitle burn, got \(burned)")
            return
        }
        #expect(burnStart == 80)
        let qBurn = query(burnURL)
        #expect(qBurn["directPlay"] == "0")
        #expect(qBurn["directStream"] == "0")
        #expect(qBurn["subtitles"] == "burn")
        #expect(qBurn["subtitleSize"] == "100")

        // 3. Clearing subtitle burn immediately restores Direct Play when audio remux and quality caps are off.
        let restored = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: item,
            decoder: .avFoundation,
            offsetSeconds: 85,
            viewport: (1920, 1080),
            quality: .original,
            burnSubtitles: false,
            subtitleMode: nil,
            forceHLSAudioRemux: false
        )
        guard case let .direct(directURL, directMedia, directContainer) = restored else {
            Issue.record("expected Direct Play after clearing subtitle burn, got \(restored)")
            return
        }
        #expect(directURL.path == "/library/parts/1/file")
        #expect(directMedia == .video && directContainer == "mp4")

        // 4. Clearing subtitle burn while audio remux is still active drops back to `directStream=1`.
        let remuxOnly = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: item,
            decoder: .avFoundation,
            offsetSeconds: 90,
            viewport: (1920, 1080),
            quality: .original,
            burnSubtitles: false,
            subtitleMode: nil,
            forceHLSAudioRemux: true
        )
        guard case let .hls(remuxOnlyURL, _, _, _) = remuxOnly else {
            Issue.record("expected HLS remux when audio remux stays active, got \(remuxOnly)")
            return
        }
        let qRemuxOnly = query(remuxOnlyURL)
        #expect(qRemuxOnly["directPlay"] == "0")
        #expect(qRemuxOnly["directStream"] == "1")
        #expect(qRemuxOnly["subtitles"] == "none")
        #expect(qRemuxOnly["subtitleSize"] == nil)
    }

    @Test func compatibleFileDirectPlays() throws {
        let item = try Fixtures.item(type: "movie", container: "mp4", videoCodec: "h264", audioCodec: "aac", width: 1920)
        let intent = try PlaybackPlanner.plan(identity: Fixtures.identity, server: Fixtures.server, item: item, decoder: .avFoundation, offsetSeconds: 0, viewport: (1920, 1080))
        guard case let .direct(url, media, container) = intent else {
            Issue.record("expected direct play, got \(intent)")
            return
        }
        #expect(url.path == "/library/parts/1/file")
        #expect(media == .video && container == "mp4")
    }

    @Test func effectiveAudioCodecOverridesAggregateMediaCodecForDirectPlayPlanning() throws {
        // Exact reproducer: aggregate media.audioCodec is "aac", English 5 is AAC,
        // while selected French 7 is DTS (unsupported natively by AVPlayer).
        let selectedDTSItem = try Fixtures.makeTestItem(
            ratingKey: "900",
            partID: 9001,
            title: "Mixed Audio Movie",
            audioCodec: "aac",
            streams: [
                ["id": 1, "streamType": 1, "codec": "h264", "selected": true],
                ["id": 5, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng"],
                ["id": 7, "streamType": 2, "codec": "dts", "language": "French", "languageCode": "fra", "selected": true],
            ]
        )

        // 1. Default planning uses effective audio stream (selected French DTS 7) -> HLS audio remux (directPlay=0&directStream=1).
        let dtsIntent = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: selectedDTSItem,
            decoder: .avFoundation,
            offsetSeconds: 45,
            viewport: (1920, 1080)
        )
        guard case let .hls(dtsURL, dtsMedia, dtsLive, dtsStart) = dtsIntent else {
            Issue.record("expected HLS audio remux for selected French DTS 7, got \(dtsIntent)")
            return
        }
        #expect(dtsMedia == .video && !dtsLive && dtsStart == 45)
        let dtsQuery = query(dtsURL)
        #expect(dtsQuery["directPlay"] == "0")
        #expect(dtsQuery["directStream"] == "1")
        #expect(dtsQuery["subtitles"] == "none")

        // 2. Same reproducer when French DTS 7 is marked default (not selected) -> still plans HLS audio remux.
        let defaultDTSItem = try Fixtures.makeTestItem(
            ratingKey: "901",
            partID: 9002,
            title: "Default DTS Movie",
            audioCodec: "aac",
            streams: [
                ["id": 5, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng"],
                ["id": 7, "streamType": 2, "codec": "dts", "language": "French", "languageCode": "fra", "default": true],
            ]
        )
        let defaultDTSIntent = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: defaultDTSItem,
            decoder: .avFoundation,
            offsetSeconds: 0,
            viewport: (1920, 1080)
        )
        guard case let .hls(defaultDTSURL, _, _, _) = defaultDTSIntent else {
            Issue.record("expected HLS audio remux for default French DTS 7, got \(defaultDTSIntent)")
            return
        }
        #expect(query(defaultDTSURL)["directPlay"] == "0")
        #expect(query(defaultDTSURL)["directStream"] == "1")

        // 3. Explicitly selecting English AAC 5 returns cleanly to Direct Play!
        let englishAAC = try #require(selectedDTSItem.audioStreams.first(where: { $0.id == 5 }))
        let englishIntent = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: selectedDTSItem,
            decoder: .avFoundation,
            offsetSeconds: 45,
            viewport: (1920, 1080),
            selectedAudio: englishAAC
        )
        guard case let .direct(directURL, directMedia, directContainer) = englishIntent else {
            Issue.record("expected Direct Play for English AAC 5, got \(englishIntent)")
            return
        }
        #expect(directURL.path == "/library/parts/9001/file")
        #expect(directMedia == .video && directContainer == "mp4")

        // 4. PCM variants (pcm_s16le) Direct Play on AVFoundation, while unsupported codecs (dca, truehd, opus, vorbis, wmav2) remux.
        let pcmItem = try Fixtures.makeTestItem(
            ratingKey: "902",
            partID: 9003,
            audioCodec: "aac",
            streams: [
                ["id": 8, "streamType": 2, "codec": "pcm_s16le", "language": "English", "languageCode": "eng", "selected": true],
            ]
        )
        let pcmIntent = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: pcmItem,
            decoder: .avFoundation,
            offsetSeconds: 0,
            viewport: (1920, 1080)
        )
        var pcmIsDirect = false
        if case .direct = pcmIntent { pcmIsDirect = true }
        #expect(pcmIsDirect)

        for unsupportedCodec in ["dca", "truehd", "vorbis", "opus", "wmav2"] {
            let unsupportedItem = try Fixtures.makeTestItem(
                ratingKey: "903",
                partID: 9004,
                audioCodec: "aac",
                streams: [
                    ["id": 9, "streamType": 2, "codec": unsupportedCodec, "language": "French", "languageCode": "fra", "selected": true],
                ]
            )
            let intent = try PlaybackPlanner.plan(
                identity: Fixtures.identity,
                server: Fixtures.server,
                item: unsupportedItem,
                decoder: .avFoundation,
                offsetSeconds: 0,
                viewport: (1920, 1080)
            )
            guard case let .hls(url, _, _, _) = intent else {
                Issue.record("expected HLS audio remux for codec \(unsupportedCodec), got \(intent)")
                continue
            }
            #expect(query(url)["directPlay"] == "0")
            #expect(query(url)["directStream"] == "1")
        }

        // 5. Part with NO audio streams falls back to aggregate media.audioCodec.
        let summaryDTSItem = try Fixtures.makeTestItem(
            ratingKey: "904",
            partID: 9005,
            audioCodec: "dts",
            streams: [
                ["id": 1, "streamType": 1, "codec": "h264", "selected": true],
            ]
        )
        let summaryIntent = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: summaryDTSItem,
            decoder: .avFoundation,
            offsetSeconds: 0,
            viewport: (1920, 1080)
        )
        guard case let .hls(summaryURL, _, _, _) = summaryIntent else {
            Issue.record("expected HLS fallback via media.audioCodec when part has no audio streams, got \(summaryIntent)")
            return
        }
        #expect(query(summaryURL)["directPlay"] == "0")
        #expect(query(summaryURL)["directStream"] == "1")
        #expect(query(summaryURL)["directStreamAudio"] == "0")
    }

    @Test func transcodeURLEmitsDirectStreamAudioZeroWhenAudioTranscodesAndOneWhenStreamCopyable() throws {
        let dtsItem = try Fixtures.makeTestItem(
            ratingKey: "920",
            partID: 9201,
            title: "DTS Audio Movie",
            audioCodec: "aac",
            streams: [
                ["id": 1, "streamType": 1, "codec": "h264", "selected": true],
                ["id": 5, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng"],
                ["id": 7, "streamType": 2, "codec": "dts", "language": "French", "languageCode": "fra", "selected": true],
            ]
        )
        let englishAAC = try #require(dtsItem.audioStreams.first(where: { $0.id == 5 }))
        let frenchDTS = try #require(dtsItem.audioStreams.first(where: { $0.id == 7 }))

        // 1. Unsupported DTS at Original -> directStream=1 (copy video), directStreamAudio=0 (transcode audio).
        let dtsOriginal = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: dtsItem,
            decoder: .avFoundation,
            offsetSeconds: 30,
            viewport: (1920, 1080),
            quality: .original,
            selectedAudio: frenchDTS
        )
        guard case let .hls(dtsOriginalURL, _, _, _) = dtsOriginal else {
            Issue.record("expected HLS for DTS at Original, got \(dtsOriginal)")
            return
        }
        let qDtsOriginal = query(dtsOriginalURL)
        #expect(qDtsOriginal["directPlay"] == "0")
        #expect(qDtsOriginal["directStream"] == "1")
        #expect(qDtsOriginal["directStreamAudio"] == "0")

        // 2. Unsupported DTS at 720p -> directStream=0 (transcode video), directStreamAudio=0 (transcode audio).
        let dts720 = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: dtsItem,
            decoder: .avFoundation,
            offsetSeconds: 30,
            viewport: (1920, 1080),
            quality: .p720,
            selectedAudio: frenchDTS
        )
        guard case let .hls(dts720URL, _, _, _) = dts720 else {
            Issue.record("expected HLS for DTS at 720p, got \(dts720)")
            return
        }
        let qDts720 = query(dts720URL)
        #expect(qDts720["directPlay"] == "0")
        #expect(qDts720["directStream"] == "0")
        #expect(qDts720["directStreamAudio"] == "0")

        // 3. Forced HLS audio remux on supported AAC -> directStream=1, directStreamAudio=0.
        let forcedRemuxAAC = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: dtsItem,
            decoder: .avFoundation,
            offsetSeconds: 30,
            viewport: (1920, 1080),
            quality: .original,
            selectedAudio: englishAAC,
            forceHLSAudioRemux: true
        )
        guard case let .hls(forcedRemuxURL, _, _, _) = forcedRemuxAAC else {
            Issue.record("expected HLS for forceHLSAudioRemux, got \(forcedRemuxAAC)")
            return
        }
        let qForcedRemux = query(forcedRemuxURL)
        #expect(qForcedRemux["directPlay"] == "0")
        #expect(qForcedRemux["directStream"] == "1")
        #expect(qForcedRemux["directStreamAudio"] == "0")

        // 4. Supported AAC at 720p without forced audio remux -> directStream=0 (scale video), directStreamAudio=1 (copy audio).
        let aac720 = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: dtsItem,
            decoder: .avFoundation,
            offsetSeconds: 30,
            viewport: (1920, 1080),
            quality: .p720,
            selectedAudio: englishAAC,
            forceHLSAudioRemux: false
        )
        guard case let .hls(aac720URL, _, _, _) = aac720 else {
            Issue.record("expected HLS for AAC at 720p, got \(aac720)")
            return
        }
        let qAac720 = query(aac720URL)
        #expect(qAac720["directPlay"] == "0")
        #expect(qAac720["directStream"] == "0")
        #expect(qAac720["directStreamAudio"] == "1")
    }

    @Test func originalQualityAsksPlexToCopyTheVideoItCanDecode() throws {
        func profile(_ codecs: String, audio: String = "aac,ac3,eac3") -> String {
            "add-transcode-target(type=videoProfile&context=streaming&protocol=hls&container=mp4&videoCodec=\(codecs)&audioCodec=\(audio)&replace=true)"
        }
        func url(
            _ item: MediaItem,
            media: PlaybackMedia = .video,
            decoder: DecoderProfile = .avFoundation,
            quality: PlaybackQuality = .original,
            burn: Bool = false,
            forceTranscode: Bool = false
        ) throws -> URL {
            try PlaybackPlanner.transcodeURL(
                identity: Fixtures.identity, server: Fixtures.server, item: item, media: media, decoder: decoder,
                quality: quality, burnSubtitles: burn, forceTranscode: forceTranscode
            )
        }
        func expectNoProfile(_ url: URL, _ why: Comment) {
            #expect(query(url)["X-Plex-Client-Profile-Name"] == nil, why)
            #expect(query(url)["X-Plex-Client-Profile-Extra"] == nil, why)
        }

        let hevc = try Fixtures.item(type: "movie", container: "mkv", videoCodec: "hevc", audioCodec: "dca", width: 3840)
        let intent = try PlaybackPlanner.plan(
            identity: Fixtures.identity, server: Fixtures.server, item: hevc, decoder: .avFoundation, offsetSeconds: 0, viewport: (1920, 1080)
        )
        guard case let .hls(hevcURL, _, _, _) = intent else {
            Issue.record("expected HLS, got \(intent)")
            return
        }
        #expect(query(hevcURL)["X-Plex-Client-Profile-Name"] == "Generic")
        #expect(query(hevcURL)["X-Plex-Client-Profile-Extra"] == profile("h264,hevc"))
        #expect(query(hevcURL)["directStreamAudio"] == "0")
        #expect(intent.transcodeDecisionURL?.query == hevcURL.query)
        #expect(hevcURL.absoluteString.contains(
            "&X-Plex-Client-Profile-Extra=add-transcode-target%28type%3DvideoProfile%26context%3Dstreaming%26protocol%3Dhls"
                + "%26container%3Dmp4%26videoCodec%3Dh264%2Chevc%26audioCodec%3Daac%2Cac3%2Ceac3%26replace%3Dtrue%29&"
        ))

        let h264 = try Fixtures.item(type: "movie", container: "mkv", videoCodec: "h264", audioCodec: "ac3", width: 1920)
        #expect(query(try url(h264))["X-Plex-Client-Profile-Extra"] == profile("h264"))
        let aacOnly = DecoderProfile(containers: ["mp4"], videoCodecs: ["h264"], audioCodecs: ["aac"], maxWidth: 3840, maxHeight: 2160)
        #expect(query(try url(h264, decoder: aacOnly))["X-Plex-Client-Profile-Extra"] == profile("h264", audio: "aac"))

        // Anything Plex has to encode keeps the platform's own limits.
        expectNoProfile(try url(hevc, quality: .p1080), "lower quality")
        expectNoProfile(try url(hevc, burn: true), "burned subtitle")
        expectNoProfile(try url(hevc, forceTranscode: true), "forced transcode")
        expectNoProfile(try url(hevc, decoder: aacOnly), "HEVC this player cannot decode")
        let mpeg2 = try Fixtures.item(type: "movie", container: "mkv", videoCodec: "mpeg2video", audioCodec: "ac3", width: 1920)
        expectNoProfile(try url(mpeg2), "a codec HLS cannot carry")
        let hevc8K = try Fixtures.item(type: "movie", container: "mkv", videoCodec: "hevc", audioCodec: "aac", width: 7680)
        expectNoProfile(try url(hevc8K), "larger than this player decodes")
        let tenBit = try Fixtures.makeTestItem(container: "mkv", streams: [["id": 1, "streamType": 1, "codec": "h264", "bitDepth": 10]])
        expectNoProfile(try url(tenBit), "10-bit H.264")
        // A title played from a library row lists no streams, only the profile's name.
        for (codec, name) in [("h264", "high 10"), ("h264", "high 4:2:2"), ("hevc", "rext")] {
            expectNoProfile(try url(Fixtures.makeTestItem(container: "mkv", videoCodec: codec, videoProfile: name)), "\(codec) \(name)")
        }
        let main10 = try Fixtures.makeTestItem(container: "mkv", videoCodec: "hevc", videoProfile: "main 10")
        #expect(query(try url(main10))["X-Plex-Client-Profile-Extra"] == profile("h264,hevc"))
        let twelveBit = try Fixtures.makeTestItem(
            container: "mkv", videoCodec: "hevc", streams: [["id": 1, "streamType": 1, "codec": "hevc", "bitDepth": 12]]
        )
        expectNoProfile(try url(twelveBit), "12-bit HEVC")
        // AVPlayer refuses an HDR stream when the display has no HDR, so there PMS has to convert it.
        let sdrDisplay = DecoderProfile.avFoundation(playsHDR: false)
        func hevcStream(_ fields: [String: Any]) throws -> MediaItem {
            let stream = fields.merging(["id": 1, "streamType": 1, "codec": "hevc", "bitDepth": 10]) { given, _ in given }
            return try Fixtures.makeTestItem(container: "mkv", videoCodec: "hevc", videoProfile: "main 10", streams: [stream])
        }
        for curve in ["smpte2084", "arib-std-b67"] {
            let hdr = try hevcStream(["colorTrc": curve])
            #expect(query(try url(hdr))["X-Plex-Client-Profile-Name"] == "Generic")
            expectNoProfile(try url(hdr, decoder: sdrDisplay), "\(curve) on a display without HDR")
        }
        expectNoProfile(try url(main10, decoder: sdrDisplay), "Main 10 that may be HDR")
        #expect(query(try url(hevcStream(["colorTrc": "bt709"]), decoder: sdrDisplay))["X-Plex-Client-Profile-Name"] == "Generic")
        expectNoProfile(try url(hevcStream(["DOVIProfile": 5])), "Dolby Vision profile 5")
        let tuned = try Fixtures.item(type: "clip", key: "/livetv/sessions/1", container: "mpegts", videoCodec: "h264", audioCodec: "ac3")
        expectNoProfile(try url(tuned), "tuned channel")
        let track = try Fixtures.item(type: "track", container: "ogg", audioCodec: "vorbis")
        #expect(query(try url(track, media: .audio))["X-Plex-Client-Profile-Name"] == nil)
        #expect(query(try url(track, media: .audio))["X-Plex-Client-Profile-Extra"]?.contains("type=musicProfile") == true)
    }

    @Test func mpvDirectPlaysWhatAVFoundationCannot() throws {
        let item = try Fixtures.item(type: "movie", container: "mkv", videoCodec: "hevc", audioCodec: "truehd", width: 3840)
        let intent = try PlaybackPlanner.plan(identity: Fixtures.identity, server: Fixtures.server, item: item, decoder: .mpv, offsetSeconds: 0, viewport: (1920, 1080))
        var isDirect = false
        if case .direct = intent { isDirect = true }
        #expect(isDirect)
    }

    @Test func audioTranscodeUsesMusicEndpoint() throws {
        let item = try Fixtures.item(type: "track", container: "ogg", audioCodec: "vorbis")
        let intent = try PlaybackPlanner.plan(identity: Fixtures.identity, server: Fixtures.server, item: item, decoder: .avFoundation, offsetSeconds: 0, viewport: (0, 0))
        guard case let .hls(url, media, _, _) = intent else {
            Issue.record("expected HLS, got \(intent)")
            return
        }
        #expect(url.path == "/music/:/transcode/universal/start.m3u8")
        #expect(query(url)["waitForSegments"] == "1")
        #expect(query(url)["subtitles"] == nil)
        #expect(query(url)["X-Plex-Client-Profile-Extra"]?.contains("type=musicProfile&context=streaming&protocol=hls") == true)
        #expect(media == .audio)
    }

    /// The server prepares the stream from there, and the player seeks to the same absolute place.
    @Test func convertedTitlesArePreparedFromWhereTheyStart() throws {
        for (type, codec) in [("movie", "h264"), ("track", nil)] {
            let item = try Fixtures.item(type: type, container: "ogg", videoCodec: codec, audioCodec: "vorbis")
            func offset(at seconds: Double, decoder: DecoderProfile = .avFoundation) throws -> String? {
                let intent = try PlaybackPlanner.plan(
                    identity: Fixtures.identity, server: Fixtures.server, item: item, decoder: decoder,
                    offsetSeconds: seconds, viewport: (1920, 1080), forceTranscode: true
                )
                guard case let .hls(url, _, false, start) = intent, let decision = intent.transcodeDecisionURL else {
                    Issue.record("expected HLS, got \(intent)")
                    return nil
                }
                #expect(start == seconds)
                #expect(query(decision)["offset"] == query(url)["offset"])
                return query(url)["offset"]
            }
            #expect(try offset(at: 754.321) == "754.321")
            #expect(try offset(at: 0) == "0")
            // mpv asks for the first piece whatever the playlist says.
            #expect(try offset(at: 754.321, decoder: .mpv) == "0")
        }
    }

    @Test func liveChannelPlaysWithoutOffsetOrWait() throws {
        let item = try Fixtures.item(type: "channel", container: "m3u8", duration: nil, partKey: "/livetv/301/live.m3u8")
        let intent = try PlaybackPlanner.plan(identity: Fixtures.identity, server: Fixtures.server, item: item, decoder: .avFoundation, offsetSeconds: 300, viewport: (1920, 1080))
        guard case let .hls(url, _, live, start) = intent else {
            Issue.record("expected HLS, got \(intent)")
            return
        }
        #expect(live && start == 0)
        #expect(query(url)["waitForSegments"] == nil)
    }

    @Test func photoBecomesImageTranscode() throws {
        let item = try Fixtures.item(type: "photo", container: "jpeg", partKey: "/library/parts/9/photo.jpg")
        let intent = try PlaybackPlanner.plan(identity: Fixtures.identity, server: Fixtures.server, item: item, decoder: .avFoundation, offsetSeconds: 0, viewport: (1200, 800))
        guard case let .image(url) = intent else {
            Issue.record("expected image, got \(intent)")
            return
        }
        #expect(url.path == "/photo/:/transcode")
        #expect(query(url)["url"] == "/library/parts/9/photo.jpg")
        #expect(query(url)["width"] == "1200")
    }

    @Test func containersWithoutPartsAreRejected() throws {
        let show = try JSONDecoder().decode(MediaItem.self, from: Data(#"{"ratingKey":"5","key":"/library/metadata/5/children","type":"show","title":"Show"}"#.utf8))
        #expect(throws: PlexError.self) {
            try PlaybackPlanner.plan(identity: Fixtures.identity, server: Fixtures.server, item: show, decoder: .avFoundation, offsetSeconds: 0, viewport: (1, 1))
        }
    }
}

@Suite("Media kinds")
struct MediaTests {
    @Test func sectionTypesMapToFiveKinds() {
        #expect(MediaKind(sectionType: "movie") == .movies)
        #expect(MediaKind(sectionType: "show") == .tv)
        #expect(MediaKind(sectionType: "artist") == .music)
        #expect(MediaKind(sectionType: "photo") == .photos)
        #expect(MediaKind(sectionType: "clip") == nil)
        #expect(MediaKind.allCases.count == 5)
    }

    @Test func aRealGuideAiringListsNoPart() throws {
        let json = #"{"ratingKey":"tv%2Eplex%2Exmltv","key":"/tv.plex.providers.epg.xmltv:73/metadata/1","type":"episode","title":"Pilot","duration":2068291856,"onAir":true,"Media":[{"id":1,"channelIdentifier":"C1.49.tunarr.com","channelVcn":"1","protocol":"livetv","beginsAt":1735865301,"endsAt":1798063135,"onAir":true}]}"#
        let item = try JSONDecoder().decode(MediaItem.self, from: Data(json.utf8))
        #expect(EpgAiring.all(gridItem: item).first?.channelIdentifier == "C1.49.tunarr.com")
        #expect(item.firstPart == nil)
    }

    @Test func epgGridPlacesAiringsInSlots() throws {
        let json = #"{"ratingKey":"301","key":"/k","type":"clip","title":"News","Media":[{"channelIdentifier":"c1","beginsAt":1800,"endsAt":5400,"onAir":true,"Part":[{"key":"/livetv/301/live.m3u8"}]}]}"#
        let airing = try #require(EpgAiring.all(gridItem: JSONDecoder().decode(MediaItem.self, from: Data(json.utf8))).first)
        let start = EpgGuide.windowStart(containing: Date(timeIntervalSince1970: 2000), slotMinutes: 30)
        #expect(start.timeIntervalSince1970 == 1800)
        let row = EpgGuide.row([airing], channel: "c1", start: start, slots: 4, slotMinutes: 30)
        #expect(row.map(\.startSlot) == [0])
        #expect(row.map(\.spanSlots) == [2])
        #expect(EpgGuide.row([airing], channel: "c2", start: start, slots: 4, slotMinutes: 30).isEmpty)
    }

    @Test func musicQueueAdvancesWithRepeatModes() throws {
        let a = try Fixtures.item(type: "track", key: "/a", container: "mp3", audioCodec: "mp3")
        let b = try Fixtures.item(type: "track", key: "/b", container: "mp3", audioCodec: "mp3")
        var queue = try #require(PlayQueue(items: [a, b]))
        let advancedToB = queue.advance()
        #expect(advancedToB && queue.index == 1)
        let advancedPastEnd = queue.advance()
        #expect(!advancedPastEnd)
        queue.repeatMode = .all
        let wrapped = queue.advance()
        #expect(wrapped && queue.index == 0)
        #expect(PlayQueue(items: []) == nil)
    }

    @Test func sourceURIRoundTrips() {
        let uri = SourceURI(machineIdentifier: "machine-1", key: "/library/metadata/7")
        #expect(uri.rawValue == "server://machine-1/com.plexapp.plugins.library/library/metadata/7")
        #expect(SourceURI(parsing: uri.rawValue) == uri)
        #expect(SourceURI(parsing: "server://machine-1/library/metadata/7") == uri)
        #expect(SourceURI(parsing: "server://only-host") == nil)
        #expect(SourceURI(parsing: "server://machine-1//evil.example/x") == nil)
    }

    @Test func authenticatedURLsStayOnTheVerifiedOrigin() throws {
        for key in ["https://evil.example/x", "//evil.example/x", "/\\evil.example", "library/parts/1"] {
            #expect(throws: PlexError.unsafeServerPath(operation: "Load", key: key)) {
                try PlexURL.server(Fixtures.server.uri, key: key, operation: "Load")
            }
        }
        let url = try PlexURL.server(
            Fixtures.server.uri,
            key: "/library/parts/1/file.m3u8?session=a%2Fb",
            items: [("X-Plex-Token", "server-token")],
            operation: "Load"
        )
        #expect(url.host == "10-0-0-2.abc.plex.direct")
        #expect(url.path == "/library/parts/1/file.m3u8")
        #expect(url.query == "session=a%2Fb&X-Plex-Token=server-token")
        let evil = try Fixtures.item(type: "movie", container: "m3u8", partKey: "//evil.example/x.m3u8")
        #expect(throws: PlexError.self) {
            try PlaybackPlanner.plan(identity: Fixtures.identity, server: Fixtures.server, item: evil, decoder: .avFoundation, offsetSeconds: 0, viewport: (1, 1))
        }
    }

    @Test func roomsHonorAdvertisedSyncPlayHostAndLiveSkipsJoin() async throws {
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: FakeHTTP([
            "together.plex.tv/rooms/r1": FakeHTTP.json(#"{"id":"r1","title":"t","users":[],"syncplayHost":"sp2.plex.tv","syncplayPort":8443}"#),
        ]))
        let session = PlexSession(user: PlexUser(id: 1, uuid: "u", username: "augie", title: "Augie", thumb: nil), token: "tok")
        let room = try await Together.join(ctx, session: session, id: "r1")
        #expect(try Together.syncPlayURL(ctx, room: room).absoluteString == "wss://sp2.plex.tv:8443/ws")
        let requests = await (ctx.transport as? FakeHTTP)?.requests ?? []
        #expect(requests.map(\.method) == [.get])
    }

    static func room(host: String?, port: Int? = nil) -> Room {
        Room(id: "r", title: "t", type: nil, sourceUri: nil, syncplayHost: host, syncplayPort: port, users: [])
    }

    @Test(arguments: ["evil.example", "plex.tv.evil.example", "evilplex.tv", "a b.plex.tv", "sp.plex.tv/x", ""])
    func liveSyncPlayRefusesHostsOffPlexTV(host: String) {
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: FakeHTTP([:]))
        #expect(throws: PlexError.self) { try Together.syncPlayURL(ctx, room: Self.room(host: host)) }
    }

    @Test func emulatorSyncPlayMustStayOnTheConfiguredOrigin() throws {
        let ctx = PlexContext(endpoints: try .emulator(origin: builtIn("http://127.0.0.1:32401")), identity: Fixtures.identity, transport: FakeHTTP([:]))
        #expect(try Together.syncPlayURL(ctx, room: Self.room(host: "127.0.0.1", port: 32401)).absoluteString == "ws://127.0.0.1:32401/ws")
        #expect(throws: PlexError.self) { try Together.syncPlayURL(ctx, room: Self.room(host: "127.0.0.1", port: 9)) }
        #expect(throws: PlexError.self) { try Together.syncPlayURL(ctx, room: Self.room(host: "sp.plex.tv", port: 32401)) }
    }

    @Test func credentialsAreScopedPerEnvironment() throws {
        #expect(Endpoints.live.credentialScope == "live")
        #expect(try Endpoints.emulator(origin: builtIn("http://127.0.0.1:32401/")).credentialScope == "emulator:http://127.0.0.1:32401")
    }
}

@Suite("Daily-driver library APIs")
struct DailyDriverLibraryTests {
    func query(_ url: URL) -> [String: String] {
        let items = URLComponents(url: url, resolvingAgainstBaseURL: false)?.queryItems ?? []
        return Dictionary(items.map { ($0.name, $0.value ?? "") }, uniquingKeysWith: { _, last in last })
    }

    @Test func timelineReportsProgressAndSurfacesTypedErrors() async throws {
        let http = FakeHTTP([
            "10-0-0-2.abc.plex.direct/:/timeline": FakeHTTP.json(#"{"MediaContainer":{"size":0}}"#),
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        try await PlexLibrary.timeline(ctx, Fixtures.server, ratingKey: "101", state: .playing, timeMs: 30_000, durationMs: 120_000)

        let req = try #require(await http.requests.first)
        #expect(req.method == .get)
        #expect(req.headers["X-Plex-Token"] == "server-token")
        let q = query(req.url)
        #expect(q["ratingKey"] == "101")
        #expect(q["key"] == "/library/metadata/101")
        #expect(q["identifier"] == "com.plexapp.plugins.library")
        #expect(q["state"] == "playing")
        #expect(q["time"] == "30000")
        #expect(q["duration"] == "120000")

        let failing = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: FakeHTTP([
            "10-0-0-2.abc.plex.direct/:/timeline": FakeHTTP.json(#"{"error":"bad"}"#, status: 400),
        ]))
        do throws(PlexError) {
            try await PlexLibrary.timeline(failing, Fixtures.server, ratingKey: "101", state: .stopped, timeMs: 0, durationMs: 0)
            Issue.record("expected httpStatus")
        } catch let .httpStatus(_, _, status) {
            #expect(status == 400)
        } catch {
            Issue.record("unexpected \(error)")
        }
    }

    @Test func scrobbleAndUnscrobbleSendLibraryIdentifier() async throws {
        let http = FakeHTTP([
            "10-0-0-2.abc.plex.direct/:/scrobble": FakeHTTP.json(#"{"MediaContainer":{"size":0}}"#),
            "10-0-0-2.abc.plex.direct/:/unscrobble": FakeHTTP.json(#"{"MediaContainer":{"size":0}}"#),
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        try await PlexLibrary.scrobble(ctx, Fixtures.server, ratingKey: "203")
        try await PlexLibrary.unscrobble(ctx, Fixtures.server, ratingKey: "203")

        let requests = await http.requests
        #expect(requests.count == 2)
        #expect(requests[0].url.path == "/:/scrobble")
        #expect(query(requests[0].url) == ["identifier": "com.plexapp.plugins.library", "key": "203"])
        #expect(requests[1].url.path == "/:/unscrobble")
        #expect(query(requests[1].url) == ["identifier": "com.plexapp.plugins.library", "key": "203"])

        let unauthorized = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: FakeHTTP([
            "10-0-0-2.abc.plex.direct/:/scrobble": FakeHTTP.json("", status: 401),
        ]))
        do throws(PlexError) {
            try await PlexLibrary.scrobble(unauthorized, Fixtures.server, ratingKey: "203")
            Issue.record("expected 401")
        } catch let .httpStatus(_, _, status) {
            #expect(status == 401)
        } catch {
            Issue.record("unexpected \(error)")
        }
    }

    @Test func continueWatchingDecodesDirectMetadataAndNestedHubs() async throws {
        let directHTTP = FakeHTTP([
            "10-0-0-2.abc.plex.direct/hubs/continueWatching": FakeHTTP.json(#"""
            {"MediaContainer":{"size":1,"Metadata":[{"ratingKey":"101","key":"/library/metadata/101","type":"movie","title":"First Light","duration":120000,"viewOffset":30000,"viewCount":0}]}}
            """#),
        ])
        let directCtx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: directHTTP)
        let directItems = try await PlexLibrary.continueWatching(directCtx, Fixtures.server)
        #expect(directItems.map(\.ratingKey) == ["101"])
        #expect(directItems.first?.progressFraction == 0.25)

        let hubHTTP = FakeHTTP([
            "10-0-0-2.abc.plex.direct/hubs/continueWatching": FakeHTTP.json(#"""
            {"MediaContainer":{"Hub":[{"hubIdentifier":"continueWatching","title":"Continue Watching","Metadata":[{"ratingKey":"203","key":"/library/metadata/203","type":"episode","title":"Orbit 1","duration":120000,"viewOffset":60000}]}]}}
            """#),
        ])
        let hubCtx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: hubHTTP)
        let hubItems = try await PlexLibrary.continueWatching(hubCtx, Fixtures.server)
        #expect(hubItems.map(\.ratingKey) == ["203"])
        #expect(hubItems.first?.progressFraction == 0.5)
    }

    @Test func searchGroupsHubsAndSkipsEmptyQueries() async throws {
        let http = FakeHTTP([
            "10-0-0-2.abc.plex.direct/hubs/search": FakeHTTP.json(#"""
            {"MediaContainer":{"size":3,"Hub":[
              {"type":"show","title":"TV Shows","size":1,"Metadata":[{"ratingKey":"201","key":"/library/metadata/201","type":"show","title":"Orbital"}]},
              {"type":"movie","title":"Movies","size":0,"Metadata":[]},
              {"type":"episode","title":"Episodes","size":1,"Metadata":[{"ratingKey":"203","key":"/library/metadata/203","type":"episode","title":"Orbit 1"}]}
            ]}}
            """#),
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        #expect(try await PlexLibrary.search(ctx, Fixtures.server, query: "   ").isEmpty)
        #expect(await http.requests.isEmpty)

        let hubs = try await PlexLibrary.search(ctx, Fixtures.server, query: "orbit")
        #expect(hubs.map(\.title) == ["TV Shows", "Episodes"])
        #expect(hubs.map(\.kind) == [.tv, .tv])
        let req = try #require(await http.requests.first)
        #expect(query(req.url)["query"] == "orbit")
    }

    @Test func metadataParsesStreamsAndMarkersWithIncludeMarkers() async throws {
        let http = FakeHTTP([
            "10-0-0-2.abc.plex.direct/library/metadata/101": FakeHTTP.json(#"""
            {"MediaContainer":{"Metadata":[{
              "ratingKey":"101","key":"/library/metadata/101","type":"movie","title":"First Light","duration":120000,"viewCount":1,
              "Marker":[
                {"type":"intro","startTimeOffset":5000,"endTimeOffset":45000},
                {"type":"credits","startTimeOffset":100000,"endTimeOffset":120000,"final":1}
              ],
              "Media":[{"container":"mkv","duration":120000,"Part":[{
                "id":55,"key":"/library/parts/55/file.mkv","container":"mkv","duration":120000,
                "Stream":[
                  {"id":1,"streamType":1,"codec":"h264","width":1920,"height":1080,"displayTitle":"1080p (H.264)","selected":true},
                  {"id":2,"streamType":2,"codec":"ac3","channels":6,"language":"English","languageCode":"eng","displayTitle":"English (AC3 5.1)","selected":1},
                  {"id":3,"streamType":2,"codec":"aac","channels":2,"language":"Japanese","languageCode":"jpn","displayTitle":"Japanese (AAC Stereo)"},
                  {"id":4,"streamType":3,"codec":"srt","language":"English","languageCode":"eng","displayTitle":"English (SRT)","forced":false},
                  {"id":5,"streamType":3,"codec":"srt","language":"English","languageCode":"eng","forced":1}
                ]
              }]}]
            }]}}
            """#),
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        let item = try await PlexLibrary.metadata(ctx, Fixtures.server, ratingKey: "101")
        let req = try #require(await http.requests.first)
        #expect(query(req.url)["includeMarkers"] == "1")
        #expect(item.isWatched)
        #expect(item.firstPart?.part.id == 55)
        #expect(item.audioStreams.map(\.id) == [2, 3])
        #expect(item.audioStreams.first?.selected == true)
        #expect(item.subtitleStreams.map(\.id) == [4, 5])
        #expect(item.subtitleStreams.last?.forced == true)
        #expect(item.activeMarker(at: 4_999) == nil)
        #expect(item.activeMarker(at: 5_000)?.kind == .intro)
        #expect(item.activeMarker(at: 105_000)?.kind == .credits)
        #expect(item.activeMarker(at: 105_000)?.isFinal == true)
    }

    @Test func selectStreamsSendsPutRequestToPartEndpoint() async throws {
        let http = FakeHTTP([
            "10-0-0-2.abc.plex.direct/library/parts/55": FakeHTTP.json(#"{"MediaContainer":{"size":0}}"#),
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        try await PlexLibrary.selectStreams(ctx, Fixtures.server, partID: 55, audioStreamID: 3, subtitleStreamID: 0)
        let req = try #require(await http.requests.first)
        #expect(req.method == .put)
        #expect(query(req.url) == ["audioStreamID": "3", "subtitleStreamID": "0", "allParts": "1"])
    }

    @Test func stopTranscodeCallsUniversalStopEndpointWithSessionID() async throws {
        let http = FakeHTTP([
            "10-0-0-2.abc.plex.direct/video/:/transcode/universal/stop": FakeHTTP.json(#"{"MediaContainer":{"size":0}}"#),
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        try await LibraryClient.stopTranscode(ctx, server: Fixtures.server, session: "session-abc-123")
        let req = try #require(await http.requests.first)
        #expect(req.method == .get)
        #expect(req.url.path == "/video/:/transcode/universal/stop")
        #expect(query(req.url) == ["session": "session-abc-123"])
        #expect(req.headers["X-Plex-Token"] == "server-token")
    }

    @Test func guideFallsBackToOnNowWhenGridReturns404() async throws {
        let dvr = DVR(key: "1", epgIdentifier: "tv.plex.providers.epg.xmltv:73", lineup: "lineup://test", devices: nil)
        let http = FakeHTTP([
            "10-0-0-2.abc.plex.direct/tv.plex.providers.epg.xmltv:73/grid": FakeHTTP.json("", status: 404),
            "10-0-0-2.abc.plex.direct/tv.plex.providers.epg.xmltv:73/hubs/onnow/all": FakeHTTP.json(#"""
            {"MediaContainer":{"Metadata":[
              {"ratingKey":"902","key":"/livetv/902","type":"clip","title":"Late Show","Media":[{"channelIdentifier":"ch-2","onAir":true,"Part":[{"key":"/livetv/902/live.m3u8"}]}]}
            ]}}
            """#),
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        let start = Date(timeIntervalSince1970: 1_800)
        let end = Date(timeIntervalSince1970: 3_600)
        let airings = try await LibraryClient.guide(ctx, Fixtures.server, dvr: dvr, from: start, to: end)
        #expect(airings.count == 1)
        #expect(airings.first?.title == "Late Show")
        #expect(airings.first?.channelIdentifier == "ch-2")
        let paths = await http.requests.map(\.url.path)
        #expect(paths == [
            "/tv.plex.providers.epg.xmltv:73/grid",
            "/tv.plex.providers.epg.xmltv:73/hubs/onnow/all",
        ])
    }

    @Test func plexURLPreservesLiteralColonsAndGuideFallsBackToOnNow() async throws {
        let built = try PlexURL.make(
            Fixtures.server.uri,
            path: "/tv.plex.providers.epg.xmltv:73/grid",
            query: ["type": "1"],
            operation: "Build EPG URL"
        )
        #expect(built.absoluteString.contains("/tv.plex.providers.epg.xmltv:73/grid"))
        #expect(!built.absoluteString.contains("%3A"))

        let dvr = DVR(key: "1", epgIdentifier: "tv.plex.providers.epg.xmltv:73", lineup: "lineup://test", devices: nil)
        let http = FakeHTTP([
            "10-0-0-2.abc.plex.direct/tv.plex.providers.epg.xmltv:73/grid": FakeHTTP.json(#"{"MediaContainer":{"size":0,"Metadata":[]}}"#),
            "10-0-0-2.abc.plex.direct/tv.plex.providers.epg.xmltv:73/hubs/onnow/all": FakeHTTP.json(#"""
            {"MediaContainer":{"Metadata":[
              {"ratingKey":"901","key":"/livetv/901","type":"clip","title":"Evening News","Media":[{"channelIdentifier":"ch-1","onAir":true,"Part":[{"key":"/livetv/901/live.m3u8"}]}]}
            ]}}
            """#),
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        let start = Date(timeIntervalSince1970: 1_800)
        let end = Date(timeIntervalSince1970: 3_600)
        let airings = try await PlexLibrary.guide(ctx, Fixtures.server, dvr: dvr, from: start, to: end)
        #expect(airings.count == 1)
        #expect(airings.first?.title == "Evening News")
        #expect(airings.first?.channelIdentifier == "ch-1")
        let urls = await http.requests.map(\.url.absoluteString)
        #expect(urls.allSatisfy { !$0.contains("%3A") })
        #expect(urls.first?.contains("/tv.plex.providers.epg.xmltv:73/grid") == true)
        let grid = URLComponents(string: urls.first ?? "")?.queryItems
        #expect(grid?.first { $0.name == "type" }?.value == "1,4")
        #expect(urls.last?.contains("/tv.plex.providers.epg.xmltv:73/hubs/onnow/all") == true)
    }

    @Test func guideReturnsEmptyWhenOnNowFallbackIsEmptyOrForbidden() async throws {
        let dvr = DVR(key: "73", epgIdentifier: "tv.plex.providers.epg.xmltv:73", lineup: "lineup://test", devices: nil)
        let http = FakeHTTP([
            "10-0-0-2.abc.plex.direct/tv.plex.providers.epg.xmltv:73/grid": FakeHTTP.json("", status: 404),
            "10-0-0-2.abc.plex.direct/tv.plex.providers.epg.xmltv:73/hubs/onnow/all": FakeHTTP.json("", status: 200),
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        let start = Date(timeIntervalSince1970: 1_800)
        let end = Date(timeIntervalSince1970: 3_600)
        let airings = try await LibraryClient.guide(ctx, Fixtures.server, dvr: dvr, from: start, to: end)
        #expect(airings.isEmpty)
    }

    @Test func streamLabelDisambiguationAndSidecarSubtitleParsing() {
        let streams = [
            MediaStream(id: 10, streamType: 3, key: "/library/streams/10", codec: "srt", language: "English", displayTitle: "English"),
            MediaStream(id: 11, streamType: 3, key: nil, codec: "pgs", language: "English", displayTitle: "English", forced: true),
            MediaStream(id: 12, streamType: 3, key: "/library/streams/12", codec: "srt", language: "English", displayTitle: "English"),
        ]
        #expect(streams[0].isSidecarTextSubtitle)
        #expect(!streams[0].isImageSubtitle)
        #expect(streams[1].isImageSubtitle)
        #expect(!streams[1].isSidecarTextSubtitle)

        let srt = """
        1
        00:00:01,500 --> 00:00:04,000
        <i>Hello</i> world!

        2
        00:00:05,000 --> 00:00:07,250
        {\\an8}Line one
        Line two
        """
        let cues = SubtitleParser.parse(srt)
        let track = SubtitleTrack(streamID: 10, cues: cues)
        #expect(cues.count == 2)
        #expect(track.activeText(at: 1_000) == nil)
        #expect(track.activeText(at: 2_000) == "Hello world!")
        #expect(track.activeText(at: 5_500) == "Line one\nLine two")

        let vtt = """
        WEBVTT

        00:02.000 --> 00:04.500 align:middle
        Cue &amp; <b>bold</b>
        """
        let vttCues = SubtitleParser.parse(vtt)
        #expect(vttCues.count == 1)
        #expect(vttCues.first?.startMs == 2_000)
        #expect(vttCues.first?.endMs == 4_500)
        #expect(vttCues.first?.text == "Cue & bold")
    }

    @Test func exactStreamMatcherHonorsFlagsScriptTitleAndIndex() {
        let englishNormal = MediaStream(id: 101, streamType: 3, index: 2, codec: "mov_text", language: "English", languageCode: "eng", displayTitle: "English")
        let englishSDH = MediaStream(id: 102, streamType: 3, index: 3, codec: "mov_text", language: "English", languageCode: "eng", displayTitle: "English SDH", hearingImpaired: true)
        let englishForced = MediaStream(id: 103, streamType: 3, index: 4, codec: "mov_text", language: "English", languageCode: "eng", displayTitle: "English (Forced)", forced: true)
        let zhHans = MediaStream(id: 104, streamType: 3, index: 5, codec: "mov_text", language: "Chinese", languageCode: "zho", displayTitle: "Chinese", title: "Simplified")
        let zhHant = MediaStream(id: 105, streamType: 3, index: 6, codec: "mov_text", language: "Chinese", languageCode: "zho", displayTitle: "Chinese", title: "Traditional")
        let allPlex = [englishNormal, englishSDH, englishForced, zhHans, zhHant]

        let avTracks = [
            MediaTrackDescriptor(id: "av-sub-0", index: 0, displayName: "English", languageCode: "en"),
            MediaTrackDescriptor(id: "av-sub-1", index: 1, displayName: "English SDH", languageCode: "en", isSDH: true),
            MediaTrackDescriptor(id: "av-sub-2", index: 2, displayName: "English Forced", languageCode: "en", isForced: true),
            MediaTrackDescriptor(id: "av-sub-3", index: 3, displayName: "Chinese (Simplified)", languageCode: "zh-Hans"),
            MediaTrackDescriptor(id: "av-sub-4", index: 4, displayName: "Chinese (Traditional)", languageCode: "zh-Hant"),
        ]

        #expect(MediaStreamMatcher.match(stream: englishNormal, in: avTracks, plexStreams: allPlex)?.id == "av-sub-0")
        #expect(MediaStreamMatcher.match(stream: englishSDH, in: avTracks, plexStreams: allPlex)?.id == "av-sub-1")
        #expect(MediaStreamMatcher.match(stream: englishForced, in: avTracks, plexStreams: allPlex)?.id == "av-sub-2")
        #expect(MediaStreamMatcher.match(stream: zhHans, in: avTracks, plexStreams: allPlex)?.id == "av-sub-3")
        #expect(MediaStreamMatcher.match(stream: zhHant, in: avTracks, plexStreams: allPlex)?.id == "av-sub-4")

        // When AVFoundation lacks the SDH track, matcher must return nil instead of picking non-SDH English.
        let withoutSDH = avTracks.filter { !$0.isSDH }
        #expect(MediaStreamMatcher.match(stream: englishSDH, in: withoutSDH, plexStreams: allPlex) == nil)

        // When MP4 mov_text omits the AVFoundation SDH flag but preserves 1-to-1 tracks, matcher selects av-sub-1.
        let avTracksWithoutSDHFlag = avTracks.map {
            MediaTrackDescriptor(
                id: $0.id,
                index: $0.index,
                displayName: $0.displayName,
                rawDisplayName: $0.rawDisplayName,
                languageCode: $0.languageCode,
                isForced: $0.isForced,
                isSDH: false
            )
        }
        #expect(MediaStreamMatcher.match(stream: englishSDH, in: avTracksWithoutSDHFlag, plexStreams: allPlex)?.id == "av-sub-1")
    }

    @Test func heroMetadataLineFormatsEpisodesMoviesAndShows() throws {
        let episode = try JSONDecoder().decode(MediaItem.self, from: Data(#"""
        {"ratingKey":"10","key":"/library/metadata/10","type":"episode","title":"Freedom Day","grandparentTitle":"Silo","parentIndex":1,"index":1,"duration":3600000}
        """#.utf8))
        #expect(episode.heroMetadataLine == "Silo · S1 · E1")

        let movie = try JSONDecoder().decode(MediaItem.self, from: Data(#"""
        {"ratingKey":"11","key":"/library/metadata/11","type":"movie","title":"Patton","year":1970,"duration":8640000}
        """#.utf8))
        #expect(movie.heroMetadataLine == "1970 · 2h 24m")

        let show = try JSONDecoder().decode(MediaItem.self, from: Data(#"""
        {"ratingKey":"12","key":"/library/metadata/12","type":"show","title":"Silo","year":2023,"leafCount":10}
        """#.utf8))
        #expect(show.heroMetadataLine == "2023 · 10 episodes")
    }

    @Test func userFacingErrorsNeverLeakPlexDirectOrIPAddresses() {
        let httpErr = PlexError.httpStatus(
            operation: "Load guide",
            url: "https://10-0-0-2.abc123.plex.direct:32400/tv.plex.providers.epg.xmltv:73/grid",
            status: 500
        )
        #expect(!httpErr.userFacingMessage.contains("plex.direct"))
        #expect(!httpErr.userFacingMessage.contains("10-0-0-2"))

        let ipErr = PlexError.transport(
            operation: "Load library",
            url: "https://192.168.1.42:32400/library/sections",
            reason: "Connection refused to 192.168.1.42:32400"
        )
        #expect(!ipErr.userFacingMessage.contains("192.168.1.42"))
    }

    @Test func aRoomThatIsGoneReadsAsEnded() {
        func words(_ status: Int) -> String {
            PlexError.httpStatus(operation: "Join room", url: "https://together.plex.tv/rooms/abc", status: status).userFacingMessage
        }
        #expect([403, 404].map(words) == Array(repeating: "This Watch Together room has ended, or you are not invited to it. Ask the host for a new link.", count: 2))
        #expect(words(500).hasPrefix("Plex ran into a problem"))
    }

    /// The same sentences as on Android: `ErrorWordsTest.kt`.
    @Test func aFailedRequestReadsPlainlyAndKeepsTheRestAsDetails() {
        let addresses = ["https://192-168-1-2.abc.plex.direct:32400/library/metadata/9?X-Plex-Token=secret", "https://plex.tv/api/v2/user"]
        for url in addresses {
            let who = url.contains("plex.direct") ? "Your Plex server " : "Plex "
            let load = "Load /library/metadata/9"
            let failures = [401, 403, 404, 429, 500, 503].map { PlexError.httpStatus(operation: load, url: url, status: $0) } + [
                .transport(operation: load, url: url, reason: "NSURLErrorDomain -1004"),
                .decoding(operation: load, url: url, reason: "keyNotFound"),
            ]
            for failure in failures {
                let problem = Problem(failure)
                #expect(problem.message.hasPrefix(who), "\(problem.message)")
                for raw in ["/", "HTTP", "50", "40", "192", "plex.direct", "NSURL", "keyNotFound", "Load", "secret"] {
                    #expect(!problem.message.contains(raw), "\(problem.message)")
                }
                #expect(problem.details?.contains(load) == true)
                #expect(problem.details?.contains("secret") == false)
            }
        }
    }
}

@Suite("Deep links, Plex Home, and Friends")
struct AccountAndDeepLinkTests {
    @Test func deepLinksParseCustomSchemeAndUniversalLinks() throws {
        #expect(MultiplexDeepLink(url: try #require(URL(string: "multiplex://room/abc-123"))) == .room(id: "abc-123"))
        #expect(MultiplexDeepLink(url: try #require(URL(string: "https://multiplex.gg/r/room-42"))) == .room(id: "room-42"))
        #expect(MultiplexDeepLink(url: try #require(URL(string: "https://multiplex.gg/room/room-77"))) == .room(id: "room-77"))
        #expect(MultiplexDeepLink(url: try #require(URL(string: "https://multiplex.gg/watch/room-88"))) == .room(id: "room-88"))
        #expect(MultiplexDeepLink(url: try #require(URL(string: "https://www.multiplex.gg/watch/room-89?join=1"))) == .room(id: "room-89"))
        #expect(MultiplexDeepLink(url: try #require(URL(string: "https://www.multiplex.gg/r/room-99?invite=1"))) == .room(id: "room-99"))
        #expect(MultiplexDeepLink(url: try #require(URL(string: "http://multiplex.gg/r/insecure"))) == nil)
        #expect(MultiplexDeepLink(url: try #require(URL(string: "http://multiplex.gg/watch/insecure"))) == nil)
        #expect(MultiplexDeepLink(url: try #require(URL(string: "https://evil.example/r/room-1"))) == nil)
        #expect(MultiplexDeepLink(url: try #require(URL(string: "multiplex://unknown/foo"))) == nil)
    }

    /// The same addresses as Android's `TitleLinkTest.kt`.
    @Test func titleLinksNameTheirServerAndReadBack() throws {
        for link in [
            MultiplexDeepLink.item(ratingKey: "42", server: "den-1"),
            .watch(ratingKey: "42", server: "den-1"),
            .collection(ratingKey: "901", title: "Cats & Dogs: 50% more", server: "den-1"),
            .room(id: "abc-123"),
        ] {
            #expect(MultiplexDeepLink(url: try #require(link.webURL)) == link)
        }
        let collection = MultiplexDeepLink.collection(ratingKey: "901", title: "Cats & Dogs: 50% more", server: "den-1")
        #expect(collection.webURL?.absoluteString == "https://multiplex.gg/collection/901?title=Cats%20%26%20Dogs%3A%2050%25%20more&server=den-1")
        #expect(MultiplexDeepLink(url: try #require(URL(string: "https://multiplex.gg/item/42"))) == .item(ratingKey: "42", server: nil))
        #expect(MultiplexDeepLink(url: try #require(URL(string: "https://multiplex.gg/collection/901"))) == .collection(ratingKey: "901", title: "Collection", server: nil))
    }

    @Test func aDamagedTitleLinkOpensNothing() throws {
        for address in [
            "https://multiplex.gg/item/", "https://multiplex.gg/item/42/extra", "https://multiplex.gg/item/4%2F2",
            "https://multiplex.gg/item/42?server=", "https://multiplex.gg/item/42?server=a/b", "https://multiplex.gg/watch/42?server=",
            "http://multiplex.gg/item/42", "https://multiplex.gg.evil.example/item/42", "https://evil.example/item/42?server=den-1",
        ] {
            #expect(MultiplexDeepLink(url: try #require(URL(string: address))) == nil, "\(address)")
        }
    }

    @Test func downloadKeysScopeStrictlyByProfileServerAndRatingKey() throws {
        let adminServerA = DownloadKey(profileUUID: "uuid-admin", serverMachineIdentifier: "srv-a", ratingKey: "101")
        let kidsServerA = DownloadKey(profileUUID: "uuid-kids", serverMachineIdentifier: "srv-a", ratingKey: "101")
        let adminServerB = DownloadKey(profileUUID: "uuid-admin", serverMachineIdentifier: "srv-b", ratingKey: "101")
        let separatorEdge1 = DownloadKey(profileUUID: "a_b", serverMachineIdentifier: "c", ratingKey: "1")
        let separatorEdge2 = DownloadKey(profileUUID: "a", serverMachineIdentifier: "b_c", ratingKey: "1")

        #expect(adminServerA != kidsServerA)
        #expect(adminServerA != adminServerB)
        #expect(adminServerA.storageID != kidsServerA.storageID)
        #expect(adminServerA.storageID != adminServerB.storageID)
        #expect(adminServerA.fileStem != kidsServerA.fileStem)
        #expect(adminServerA.fileStem != adminServerB.fileStem)
        #expect(separatorEdge1.storageID != separatorEdge2.storageID)
        #expect(separatorEdge1.fileStem != separatorEdge2.fileStem)

        #expect(adminServerA.belongsTo(profileUUID: "uuid-admin", serverMachineIdentifier: "srv-a"))
        #expect(!adminServerA.belongsTo(profileUUID: "uuid-kids", serverMachineIdentifier: "srv-a"))
        #expect(!adminServerA.belongsTo(profileUUID: "uuid-admin", serverMachineIdentifier: "srv-b"))
        #expect(!adminServerA.belongsTo(profileUUID: nil, serverMachineIdentifier: "srv-a"))

        let progressMid = OfflinePlaybackProgress(key: adminServerA, title: "Patton", positionMs: 50_000, durationMs: 100_000, isFinished: false)
        #expect(progressMid.startMs == 50_000)
        let progressEnd = OfflinePlaybackProgress(key: adminServerA, title: "Patton", positionMs: 92_000, durationMs: 100_000, isFinished: true, isAtEnd: true)
        #expect(progressEnd.startMs == 0)

        let roundTripped = try JSONDecoder().decode(OfflinePlaybackProgress.self, from: JSONEncoder().encode(progressEnd))
        #expect(roundTripped == progressEnd)
        // Saved by a version that kept a mark and the place only.
        let saved = Data(#"{"key":{"profileUUID":"u","serverMachineIdentifier":"s","ratingKey":"1"},"title":"T","positionMs":95,"durationMs":100,"scrobbled":true,"updatedAt":0}"#.utf8)
        let old = try JSONDecoder().decode(OfflinePlaybackProgress.self, from: saved)
        #expect(old.isFinished && old.isAtEnd)
    }

    @Test func targetServerAndOfflineFlushNeverReportServerADownloadToServerB() async throws {
        let serverA = VerifiedServer(
            name: "Server A",
            machineIdentifier: "srv-a",
            uri: builtIn("https://server-a.abc.plex.direct:32400"),
            accessToken: "token-a",
            local: true,
            relay: false
        )
        let serverB = VerifiedServer(
            name: "Server B",
            machineIdentifier: "srv-b",
            uri: builtIn("https://server-b.abc.plex.direct:32400"),
            accessToken: "token-b",
            local: true,
            relay: false
        )
        let keyServerA = DownloadKey(profileUUID: "uuid-admin", serverMachineIdentifier: "srv-a", ratingKey: "101")
        let keyOtherProfile = DownloadKey(profileUUID: "uuid-kids", serverMachineIdentifier: "srv-a", ratingKey: "101")

        // Playing a Server A download while Server B is selected must resolve to nil, never Server B.
        #expect(DownloadKey.targetServer(activeServer: serverB, downloadKey: keyServerA) == nil)
        #expect(DownloadKey.targetServer(activeServer: nil, downloadKey: keyServerA) == nil)
        #expect(DownloadKey.targetServer(activeServer: serverA, downloadKey: keyServerA) == serverA)
        #expect(DownloadKey.targetServer(activeServer: serverB, downloadKey: nil) == serverB)

        let recordA = OfflinePlaybackProgress(
            key: keyServerA,
            title: "Patton",
            positionMs: 92_000,
            durationMs: 100_000,
            isFinished: true
        )
        let recordOtherProfile = OfflinePlaybackProgress(
            key: keyOtherProfile,
            title: "Kids Show",
            positionMs: 50_000,
            durationMs: 100_000,
            isFinished: false
        )

        #expect(recordA.matchingServer(forProfile: "uuid-admin", in: [serverB]) == nil)
        #expect(recordA.matchingServer(forProfile: "uuid-kids", in: [serverA]) == nil)
        #expect(recordA.matchingServer(forProfile: "uuid-admin", in: [serverB, serverA]) == serverA)

        // When only Server B is connected, flush must NOT send Server A's progress to Server B and must preserve it.
        let httpOnlyB = FakeHTTP([
            "server-b.abc.plex.direct/:/timeline": FakeHTTP.json(#"{"MediaContainer":{"size":0}}"#),
            "server-b.abc.plex.direct/:/scrobble": FakeHTTP.json(#"{"MediaContainer":{"size":0}}"#),
        ])
        let ctxOnlyB = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: httpOnlyB)
        let resultOnlyB = await OfflinePlaybackProgress.flush(
            [recordA, recordOtherProfile],
            profileUUID: "uuid-admin",
            servers: [serverB],
            context: ctxOnlyB
        )
        #expect(resultOnlyB.flushedKeys.isEmpty)
        #expect(resultOnlyB.failures.isEmpty)
        #expect(await httpOnlyB.requests.isEmpty)

        // Once Server A reconnects, flush sends the finished title strictly to Server A, as one view, and ignores other profiles.
        let httpBoth = FakeHTTP([
            "server-a.abc.plex.direct/library/metadata/101": FakeHTTP.json(#"{"MediaContainer":{"Metadata":[{"ratingKey":"101","key":"/library/metadata/101","type":"movie","title":"Patton"}]}}"#),
            "server-a.abc.plex.direct/:/timeline": FakeHTTP.json(#"{"MediaContainer":{"size":0}}"#),
            "server-a.abc.plex.direct/:/scrobble": FakeHTTP.json(#"{"MediaContainer":{"size":0}}"#),
            "server-b.abc.plex.direct/:/timeline": FakeHTTP.json(#"{"MediaContainer":{"size":0}}"#),
            "server-b.abc.plex.direct/:/scrobble": FakeHTTP.json(#"{"MediaContainer":{"size":0}}"#),
        ])
        let ctxBoth = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: httpBoth)
        let resultBoth = await OfflinePlaybackProgress.flush(
            [recordA, recordOtherProfile],
            profileUUID: "uuid-admin",
            servers: [serverB, serverA],
            context: ctxBoth
        )
        #expect(resultBoth.flushedKeys == [keyServerA])
        #expect(resultBoth.failures.isEmpty)
        let requests = await httpBoth.requests
        #expect(requests.allSatisfy { $0.url.host == "server-a.abc.plex.direct" })
        #expect(requests.allSatisfy { $0.headers["X-Plex-Token"] == "token-a" })
        #expect(requests.map(\.url.path) == ["/library/metadata/101", "/:/scrobble"])
    }

    @Test func plexHomeListsUsersAndSwitchesWithPIN() async throws {
        let http = FakeHTTP([
            "plex.tv/api/v2/home/users": FakeHTTP.json(#"""
            {"id":1,"name":"Haus","users":[
              {"id":10,"uuid":"uuid-admin","title":"Augie","username":"augie","admin":true,"protected":true,"restricted":false,"guest":false},
              {"id":11,"uuid":"uuid-kids","title":"Kids","admin":false,"protected":false,"restricted":true,"guest":false}
            ]}
            """#),
            "plex.tv/api/v2/home/users/uuid-admin/switch": FakeHTTP.json(#"""
            {"id":10,"uuid":"uuid-admin","username":"augie","title":"Augie","thumb":"https://plex.tv/u.png","authToken":"switched-token"}
            """#),
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        let users = try await PlexHomeClient.users(ctx, token: "root-token")
        #expect(users.count == 2)
        #expect(users[0].uuid == "uuid-admin" && users[0].isAdmin && users[0].isProtected)
        #expect(users[1].displayName == "Kids" && users[1].isRestricted)

        let switched = try await PlexHomeClient.switchUser(ctx, token: "root-token", userUUID: "uuid-admin", pin: "1234")
        #expect(switched.token == "switched-token")
        #expect(switched.user.username == "augie")
        let req = try #require(await http.requests.last)
        #expect(req.method == .post)
        #expect(req.url.path == "/api/v2/home/users/uuid-admin/switch")
        #expect(req.url.query == "pin=1234")
        #expect(req.headers["X-Plex-Token"] == "root-token")
    }

    @Test func friendsClientParsesPlexUsersXML() async throws {
        let xml = #"""
        <?xml version="1.0" encoding="UTF-8"?>
        <MediaContainer friendlyName="myPlex" identifier="com.plexapp.plugins.myplex" size="2">
          <User id="202" title="Sam &amp; Co" username="sammy" thumb="https://plex.tv/users/sam/avatar">
            <Server id="1" name="Home" />
          </User>
          <User id="101" title="Alex" username="alex" thumb="https://plex.tv/users/alex/avatar" />
          <User id="101" title="Alex Duplicate" username="alex" />
        </MediaContainer>
        """#
        let http = FakeHTTP([
            "plex.tv/api/users": { _ in HTTPResponse(status: 200, body: Data(xml.utf8)) },
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        let friends = try await FriendsClient.list(ctx, token: "user-token")
        #expect(friends.map(\.id) == [101, 202])
        #expect(friends.map(\.displayName) == ["Alex", "Sam & Co"])
        #expect(friends.last?.username == "sammy")
        #expect(friends.last?.thumb == "https://plex.tv/users/sam/avatar")
        let req = try #require(await http.requests.first)
        #expect(req.headers["Accept"]?.contains("xml") == true)
        #expect(req.headers["X-Plex-Token"] == "user-token")
    }
}

@Suite("SyncPlay frames and session")
struct SyncPlayTests {
    @Test func decodesInboundFramesAndConvertsSecondsToMs() throws {
        let state = try SyncPlayFrames.decode(#"{"State":{"commandId":3,"playstate":{"paused":false,"position":12.5,"setBy":"sam"}}}"#)
        guard case let .state(frame) = state else {
            Issue.record("expected State, got \(state)")
            return
        }
        #expect(frame.commandId == 3 && frame.positionMs == 12500 && frame.playstate.setBy == "sam")

        let list = try SyncPlayFrames.decode(#"{"List":{"room-1":{"augie":{"isReady":true},"sam":{}}}}"#)
        #expect(list == .list(["room-1": ["augie": .init(isReady: true), "sam": .init(isReady: nil)]]))
        #expect(throws: PlexError.self) { try SyncPlayFrames.decode(#"{"Nope":{}}"#) }
        #expect(throws: PlexError.self) { try SyncPlayFrames.decode("not json") }
    }

    @Test func encodesOutboundStateInSeconds() throws {
        let frame = try SyncPlayFrames.state(commandID: 11, paused: false, positionMs: 120_000, doSeek: true, nowMs: 2000)
        guard case let .state(state) = try SyncPlayFrames.decode(frame) else {
            Issue.record("expected State, got \(frame)")
            return
        }
        #expect(state.commandId == 11)
        #expect(state.playstate.position == 120)
        #expect(state.positionMs == 120_000)
        #expect(state.playstate.doSeek == true)
        #expect(frame.contains(#""ignoringOnTheFly":{"client":11}"#))
        #expect(try SyncPlayFrames.hello(username: "augie", room: "r") == #"{"Hello":{"room":{"name":"r"},"username":"augie","version":"1.6.4"}}"#)
    }

    /// The local emulator speaks JSON Ping/Pong and numbered `commandId` claims; live Plex does not.
    static let emulatorSyncPlayURL = builtIn("ws://127.0.0.1:32401/syncplay")

    static func session(_ socket: FakeSocket) -> SyncPlaySession {
        SyncPlaySession(
            options: .init(url: Self.emulatorSyncPlayURL, token: "tok", room: "room-1", username: "augie", timeout: .seconds(2)),
            transport: socket,
            now: { 10_000 }
        )
    }

    static func serverReplies(_ frame: String) -> [String] {
        if frame.contains("\"Hello\"") {
            return [
                #"{"Hello":{"version":"1.6.4","username":"augie","room":{"name":"room-1"}}}"#,
                #"{"State":{"commandId":4,"playstate":{"paused":true,"position":30,"setBy":"sam"}}}"#,
            ]
        }
        if frame.contains("\"List\"") { return [#"{"List":{"room-1":{"augie":{"isReady":true},"sam":{"isReady":false}}}}"#] }
        return []
    }

    @Test func handshakeAdoptsRoomStateAndBroadcastsLocalSeek() async throws {
        let socket = FakeSocket(onSend: Self.serverReplies)
        let session = Self.session(socket)
        try await session.connect()
        #expect(await socket.connectedURL?.query == "X-Plex-Token=tok")
        #expect(await session.machine.commandID == 4)
        #expect(await session.machine.positionMs == 30_000)
        #expect(await session.isOpen)

        try await session.seek(to: 45_000)
        let last = try #require(await socket.sent.last)
        let decoded = try SyncPlayFrames.decode(last)
        guard case let .state(state) = decoded else {
            Issue.record("expected outbound State, got \(decoded)")
            return
        }
        #expect(state.commandId == 5 && state.positionMs == 45_000 && state.playstate.doSeek == true)
        await session.close()
    }

    @Test func unknownNonPlexFramesAreRejectedAtDecodeBoundary() {
        #expect(throws: PlexError.syncPlay(.undecodableFrame(reason: "no known SyncPlay frame key"))) {
            _ = try SyncPlayFrames.decode(#"{"Chat":{"id":"m1","username":"sam","body":"hi","sentAtMs":1}}"#)
        }
        #expect(throws: PlexError.syncPlay(.undecodableFrame(reason: "no known SyncPlay frame key"))) {
            _ = try SyncPlayFrames.decode(#"{"Reaction":{"id":"r1","username":"sam","emoji":"popcorn","sentAtMs":2}}"#)
        }
    }

    @Test func liveCounterOnlyFramesAreAcknowledgedAndPingIsNeverAnswered() async throws {
        let socket = FakeSocket(onSend: { frame in
            if frame.contains("\"Hello\"") {
                return [
                    #"{"Hello":{"version":"1.6.4","username":"augie","room":{"name":"room-1"}}}"#,
                    #"{"State":{"playstate":{"paused":false,"position":30,"setBy":"sam"},"ignoringOnTheFly":{"server":1}}}"#,
                ]
            }
            return []
        })
        let session = Self.liveSession(socket)
        try await session.connect()
        #expect(await session.machine.commandID == 1)
        #expect(await session.machine.positionMs == 30_000)
        let ack = try #require(await socket.sent.last)
        #expect(ack.contains(#""ignoringOnTheFly":{"client":0,"server":1}"#) && !ack.contains("commandId"))

        await socket.deliver(#"{"Ping":42}"#)
        await socket.deliver(#"{"Set":{"ready":{"username":"sam","isReady":true}}}"#)
        for await event in session.events { if case .seats = event { break } }
        // Live Plex never speaks Ping/Pong: a stray Ping is not answered.
        #expect(await !socket.sent.contains(where: { $0.contains("\"Pong\"") }))
        await session.close()
    }

    static func liveSession(_ socket: FakeSocket) -> SyncPlaySession {
        SyncPlaySession(
            options: .init(url: builtIn("wss://syncplay.plex.tv/ws"), token: nil, room: "room-1", username: "augie", timeout: .seconds(2)),
            transport: socket,
            now: { 10_000 }
        )
    }

    static func liveReplies(initial: String) -> @Sendable (String) -> [String] {
        { frame in
            frame.contains("\"Hello\"")
                ? [#"{"Hello":{"version":"1.6.4","username":"augie","room":{"name":"room-1"}}}"#, initial]
                : []
        }
    }

    @Test func liveSocketsOmitTheTokenAndHeartbeatsGetAStateReplyWithPing() async throws {
        let socket = FakeSocket(onSend: Self.liveReplies(initial: #"{"State":{"playstate":{"paused":false,"position":75,"setBy":"sam"},"ping":{"latencyCalculation":1}}}"#))
        let session = Self.liveSession(socket)
        try await session.connect()
        #expect(await socket.connectedURL?.query == nil)
        #expect(await session.machine.commandID == 0)
        #expect(await session.hasAuthoritativeState)
        // The room's video opens there.
        #expect(await session.machine.positionMs == 75_000)
        let reply = try #require(await socket.sent.last)
        #expect(reply.contains(#""ignoringOnTheFly":{"client":0,"server":0}"#))
        #expect(reply.contains(#""latencyCalculation":1"#) && reply.contains(#""clientLatencyCalculation":10"#))
        await session.close()
    }

    @Test func counterOnlyClientAckConfirmsOnlyTheClaimItNames() async throws {
        let socket = FakeSocket(onSend: Self.liveReplies(initial: #"{"State":{"playstate":{"paused":true,"position":0}}}"#))
        let session = Self.liveSession(socket)
        try await session.connect()
        #expect(!(await session.hasAuthoritativeState))
        try await session.seek(to: 20_000)
        try await session.seek(to: 30_000)
        let stale = #"{"State":{"playstate":{"paused":true,"position":20},"ignoringOnTheFly":{"client":1}}}"#
        let current = #"{"State":{"playstate":{"paused":true,"position":30},"ignoringOnTheFly":{"client":2}}}"#
        let claimed = await session.machine
        #expect(SyncPlaySession.remoteEvent(for: try Self.state(stale), machine: claimed, username: "augie", nowMs: 1, localPositionMs: nil) == nil)
        #expect(SyncPlaySession.remoteEvent(for: try Self.state(current), machine: claimed, username: "augie", nowMs: 1, localPositionMs: nil) != nil)
        await socket.deliver(stale)
        await socket.deliver(current)
        await socket.deliver(#"{"Set":{"ready":{"username":"sam","isReady":true}}}"#)
        for await event in session.events { if case .seats = event { break } }
        #expect(await session.machine.authority == .confirmed)
        #expect(await session.machine.commandID == 2)
        await session.close()
    }

    static func state(_ raw: String) throws -> SyncPlayFrames.State {
        guard case let .state(state) = try SyncPlayFrames.decode(raw) else { throw PlexError.syncPlay(.undecodableFrame(reason: "expected State")) }
        return state
    }

    @Test func silentServerTimesOut() async {
        let session = SyncPlaySession(
            options: .init(url: Self.emulatorSyncPlayURL, token: "t", room: "quiet", username: "augie", timeout: .milliseconds(50)),
            transport: FakeSocket()
        )
        await #expect(throws: PlexError.syncPlay(.timeout(room: "quiet", waitedMs: 50))) {
            try await session.connect()
        }
    }

    /// `Set.ready` is the player's automatic buffer readiness, never a user toggle: it follows the
    /// engine's loaded/buffering state, is sent once per transition, and is resent after a drop.
    @Test func playerBufferReadinessDrivesSetReadyOncePerTransition() async throws {
        let socket = FakeSocket(onSend: Self.serverReplies)
        let session = Self.session(socket)
        try await session.connect()
        let readyFrames = [try SyncPlayFrames.ready(true), try SyncPlayFrames.ready(false)]
        let sentBefore = await socket.sent.count

        var reporter = ReadyReporter()
        let samples: [(isReadyToPlay: Bool, isBuffering: Bool, connected: Bool)] = [
            (false, false, true), // loading: not ready
            (false, false, true), // unchanged: deduplicated
            (true, true, true), // loaded but still buffering: unchanged
            (true, false, true), // buffered enough: ready
            (true, false, true), // unchanged: deduplicated
            (true, true, true), // rebuffering: not ready
            (true, false, false), // link down: nothing sent
            (true, false, true), // reconnected: ready resent
        ]
        for sample in samples {
            let playerReady = ReadyReporter.isPlayerReady(isReadyToPlay: sample.isReadyToPlay, isBuffering: sample.isBuffering)
            if let isReady = reporter.next(playerReady: playerReady, connected: sample.connected) {
                try await session.setReady(isReady)
            }
        }
        let sent = await socket.sent.dropFirst(sentBefore).filter { readyFrames.contains($0) }
        #expect(sent == [
            try SyncPlayFrames.ready(false),
            try SyncPlayFrames.ready(true),
            try SyncPlayFrames.ready(false),
            try SyncPlayFrames.ready(true),
        ])

        // Joining or reconnecting resets the report so the current readiness is announced again.
        #expect(reporter.next(playerReady: true, connected: true) == nil)
        reporter.reset()
        #expect(reporter.next(playerReady: true, connected: true) == true)
        await session.close()
    }

    @Test func actionsBeforeConnectAreRefused() async {
        let session = Self.session(FakeSocket())
        await #expect(throws: PlexError.syncPlay(.notConnected(room: "room-1"))) {
            try await session.setReady(true)
        }
        await #expect(throws: PlexError.syncPlay(.notConnected(room: "room-1"))) {
            try await session.seek(to: 42_000)
        }
        // Refused seek while disconnected must never leave a phantom claim on the arbiter.
        #expect(await session.machine.commandID == 0)
        #expect(await session.machine.authority == .confirmed)
    }

    @Test func silentBlackholeSendsPingClosesDeadSocketRollsBackClaimAndConvergesOnReconnect() async throws {
        let clock = TestClock(10_000)
        let transport = ScriptedSocketTransport { index in
            FakeSocket(onSend: { frame in
                guard frame.contains("\"Hello\"") else { return [] }
                if index == 0 {
                    return [
                        #"{"Hello":{"version":"1.6.4","username":"augie","room":{"name":"room-1"}}}"#,
                        #"{"State":{"commandId":4,"playstate":{"paused":false,"position":30,"setBy":"sam"}}}"#,
                    ]
                }
                // Reconnect: server replays room state at commandId 4 (unacknowledged claim 5 was lost on blackhole).
                return [
                    #"{"Hello":{"version":"1.6.4","username":"augie","room":{"name":"room-1"}}}"#,
                    #"{"State":{"commandId":4,"playstate":{"paused":false,"position":52,"setBy":"sam"}}}"#,
                ]
            })
        }

        let session = SyncPlaySession(
            options: .init(
                url: Self.emulatorSyncPlayURL,
                token: "tok",
                room: "room-1",
                username: "augie",
                timeout: .seconds(2),
                liveness: .init(idlePingMs: 15_000, pongTimeoutMs: 5_000)
            ),
            transport: transport,
            now: { clock.now() }
        )

        try await session.connect()
        #expect(await session.machine.commandID == 4)
        #expect(await session.machine.positionMs == 30_000)
        #expect(await session.machine.authority == .confirmed)

        // Issue an unacknowledged local seek that disappears into the silent blackhole.
        try await session.seek(to: 90_000)
        #expect(await session.machine.commandID == 5)
        #expect(await session.machine.positionMs == 90_000)
        #expect(await session.machine.authority == .claimed)

        let socket0 = try #require(await transport.connections.first)

        // 1ms before idle ping threshold: still healthy, no Ping sent.
        clock.advance(by: 14_999)
        #expect(await session.pollLiveness() == .none)
        #expect(await !socket0.sent.contains(where: { $0.contains("\"Ping\"") }))
        #expect(await session.isOpen)

        // Reach idlePingMs (15_000ms): watchdog sends Ping and waits for Pong.
        clock.advance(by: 1)
        #expect(await session.pollLiveness() == .sendPing)
        #expect(await socket0.sent.contains(#"{"Ping":25000}"#))
        #expect(await session.isOpen)

        // 1ms before pong timeout: still open, no duplicate Ping.
        clock.advance(by: 4_999)
        #expect(await session.pollLiveness() == .none)
        #expect(await socket0.sent.filter { $0.contains("\"Ping\"") }.count == 1)
        #expect(await session.isOpen)

        // Reach pongTimeoutMs (5_000ms after Ping): blackhole declared dead, socket closed, claim rolled back.
        clock.advance(by: 1)
        #expect(await session.pollLiveness() == .timedOut)
        #expect(await socket0.isClosed)
        #expect(await !session.isOpen)
        #expect(await session.machine.commandID == 4)
        #expect(await session.machine.positionMs == 30_000)
        #expect(await session.machine.paused == false)
        #expect(await session.machine.authority == .confirmed)

        var closedReason: String?
        for await event in session.events {
            if case let .closed(reason) = event {
                closedReason = reason
                break
            }
        }
        #expect(closedReason?.contains("timed out") == true)

        // Reconnect: replayed room state at commandId 4 is accepted (never rejected as stale) and converges to 52_000ms.
        clock.advance(by: 2_000)
        try await session.reconnect()
        #expect(await transport.connections.count == 2)
        #expect(await session.isOpen)
        #expect(await session.machine.commandID == 4)
        #expect(await session.machine.positionMs == 52_000)
        #expect(await session.machine.paused == false)
        #expect(await session.machine.authority == .confirmed)

        await session.close()
    }

    @Test func silentBlackholeBackgroundWatchdogClosesAndRollsBackAutomatically() async throws {
        let socket = FakeSocket(onSend: { frame in
            guard frame.contains("\"Hello\"") else { return [] }
            return [
                #"{"Hello":{"version":"1.6.4","username":"augie","room":{"name":"room-1"}}}"#,
                #"{"State":{"commandId":4,"playstate":{"paused":false,"position":30,"setBy":"sam"}}}"#,
            ]
        })
        let session = SyncPlaySession(
            options: .init(
                url: Self.emulatorSyncPlayURL,
                token: "tok",
                room: "room-1",
                username: "augie",
                timeout: .seconds(2),
                liveness: .init(idlePingMs: 30, pongTimeoutMs: 30)
            ),
            transport: socket
        )

        try await session.connect()
        try await session.setPaused(true, at: 77_000)
        #expect(await session.machine.commandID == 5)
        #expect(await session.machine.authority == .claimed)

        var closedReason: String?
        for await event in session.events {
            if case let .closed(reason) = event {
                closedReason = reason
                break
            }
        }

        #expect(closedReason?.contains("timed out") == true)
        #expect(await socket.sent.contains(where: { $0.contains("\"Ping\"") }))
        #expect(await socket.isClosed)
        #expect(await !session.isOpen)
        #expect(await session.machine.commandID == 4)
        #expect(await session.machine.paused == false)
        #expect(await session.machine.positionMs == 30_000)
        #expect(await session.machine.authority == .confirmed)

        await session.close()
    }

    @Test func inboundPongAfterLivenessPingKeepsSessionAlive() async throws {
        let clock = TestClock(10_000)
        let socket = FakeSocket(onSend: Self.serverReplies)
        let session = SyncPlaySession(
            options: .init(
                url: Self.emulatorSyncPlayURL,
                token: "tok",
                room: "room-1",
                username: "augie",
                timeout: .seconds(2),
                liveness: .init(idlePingMs: 15_000, pongTimeoutMs: 5_000)
            ),
            transport: socket,
            now: { clock.now() }
        )

        try await session.connect()
        // Wait for the initial List reply from `serverReplies` to be processed at t = 10_000
        // before advancing the clock.
        for await event in session.events {
            if case .seats = event { break }
        }
        clock.advance(by: 15_000)
        #expect(await session.pollLiveness() == .sendPing)
        #expect(await socket.sent.contains(#"{"Ping":25000}"#))

        // Server answers with Pong before pongTimeoutMs elapses.
        clock.advance(by: 2_000)
        await socket.deliver(#"{"Pong":25000}"#)
        await socket.deliver(#"{"Set":{"ready":{"username":"sam","isReady":true}}}"#)
        for await event in session.events {
            if case .seats = event { break }
        }

        // Advance past the original pong timeout (30_000ms) while staying within 15_000ms of the Pong (27_000ms).
        clock.advance(by: 10_000)
        #expect(await session.pollLiveness() == .none)
        #expect(await session.isOpen)
        #expect(await !socket.isClosed)

        await session.close()
    }

    @Test func unexpectedSocketDropRollsBackMultipleUnacknowledgedClaimsForReconnect() async throws {
        let transport = ScriptedSocketTransport { index in
            FakeSocket(onSend: { frame in
                guard frame.contains("\"Hello\"") else { return [] }
                return [
                    #"{"Hello":{"version":"1.6.4","username":"augie","room":{"name":"room-1"}}}"#,
                    #"{"State":{"commandId":3,"playstate":{"paused":true,"position":15,"setBy":"sam"}}}"#,
                ]
            })
        }
        let session = SyncPlaySession(
            options: .init(
                url: Self.emulatorSyncPlayURL,
                token: "tok",
                room: "room-1",
                username: "augie",
                timeout: .seconds(2)
            ),
            transport: transport,
            now: { 10_000 }
        )

        try await session.connect()
        #expect(await session.machine.commandID == 3)
        #expect(await session.machine.positionMs == 15_000)
        #expect(await session.machine.paused == true)

        // Two stacked unacknowledged local commands before the socket unexpectedly closes.
        try await session.seek(to: 45_000)
        try await session.setPaused(false, at: 46_000)
        #expect(await session.machine.commandID == 5)
        #expect(await session.machine.authority == .claimed)

        let socket0 = try #require(await transport.connections.first)
        await socket0.close()

        for await event in session.events {
            if case .closed = event { break }
        }

        // Must roll back all the way to the last server-confirmed state (commandId 3, paused at 15s).
        #expect(await session.machine.commandID == 3)
        #expect(await session.machine.positionMs == 15_000)
        #expect(await session.machine.paused == true)
        #expect(await session.machine.authority == .confirmed)

        // Reconnect: replayed commandId 3 state is accepted cleanly.
        try await session.reconnect()
        #expect(await transport.connections.count == 2)
        #expect(await session.machine.commandID == 3)
        #expect(await session.machine.positionMs == 15_000)
        #expect(await session.machine.paused == true)
        #expect(await session.machine.authority == .confirmed)

        await session.close()
    }

    @Test func stallAndRebufferDriftTriggersSoftNudgeAndHardSeek() async throws {
        let clock = TestClock(10_000)
        let measured = TestPositionBox(30_000)
        let socket = FakeSocket(onSend: { frame in
            guard frame.contains("\"Hello\"") else { return [] }
            return [
                #"{"Hello":{"version":"1.6.4","username":"augie","room":{"name":"room-1"}}}"#,
                #"{"State":{"commandId":1,"playstate":{"paused":false,"position":30,"setBy":"sam"}}}"#,
            ]
        })
        let session = SyncPlaySession(
            options: .init(
                url: Self.emulatorSyncPlayURL,
                token: "tok",
                room: "room-1",
                username: "augie",
                timeout: .seconds(2),
                localPositionMs: { measured.get() }
            ),
            transport: socket,
            now: { clock.now() }
        )

        try await session.connect()
        // Drain handshake playback event.
        for await event in session.events {
            if case .playback = event { break }
        }

        // 1. Short micro-stall: local player lagged 160ms behind room -> soft_nudge faster.
        clock.advance(by: 2_000)
        measured.set(31_840)
        await socket.deliver(#"{"State":{"commandId":2,"playstate":{"paused":false,"position":32,"setBy":"sam"}}}"#)
        var softAheadOutcome: SyncplayOutcome?
        for await event in session.events {
            if case let .playback(outcome, _) = event {
                softAheadOutcome = outcome
                break
            }
        }
        let nudgeFast = try #require(softAheadOutcome)
        #expect(nudgeFast.accepted)
        guard case let .softNudge(fastRate, fastDrift) = nudgeFast.action else {
            Issue.record("expected softNudge for 160ms stall drift, got \(nudgeFast.action)")
            await session.close()
            return
        }
        #expect(fastDrift == 160)
        #expect(fastRate > 1.0 && fastRate <= DriftConfig.standard.maxRate)

        // 2. Slight overshoot: local player is 120ms ahead -> soft_nudge slower.
        clock.advance(by: 2_000)
        measured.set(34_120)
        await socket.deliver(#"{"State":{"commandId":3,"playstate":{"paused":false,"position":34,"setBy":"sam"}}}"#)
        var softBehindOutcome: SyncplayOutcome?
        for await event in session.events {
            if case let .playback(outcome, _) = event {
                softBehindOutcome = outcome
                break
            }
        }
        let nudgeSlow = try #require(softBehindOutcome)
        guard case let .softNudge(slowRate, slowDrift) = nudgeSlow.action else {
            Issue.record("expected softNudge for -120ms drift, got \(nudgeSlow.action)")
            await session.close()
            return
        }
        #expect(slowDrift == -120)
        #expect(slowRate < 1.0 && slowRate >= DriftConfig.standard.minRate)

        // 3. Prolonged rebuffer stall: local player froze 2_500ms behind -> hard_seek to room position at 1.0x.
        clock.advance(by: 3_000)
        measured.set(34_500)
        await socket.deliver(#"{"State":{"commandId":4,"playstate":{"paused":false,"position":37,"setBy":"sam"}}}"#)
        var rebufferOutcome: SyncplayOutcome?
        for await event in session.events {
            if case let .playback(outcome, _) = event {
                rebufferOutcome = outcome
                break
            }
        }
        let hardSeek = try #require(rebufferOutcome)
        #expect(hardSeek.accepted)
        #expect(hardSeek.action == .hardSeek(targetPositionMs: 37_000, paused: false))
        #expect(hardSeek.playbackRate == 1.0)

        // 4. Within deadzone (25ms): no seek and no rate nudge.
        clock.advance(by: 2_000)
        measured.set(38_975)
        await socket.deliver(#"{"State":{"commandId":5,"playstate":{"paused":false,"position":39,"setBy":"sam"}}}"#)
        var deadzoneOutcome: SyncplayOutcome?
        for await event in session.events {
            if case let .playback(outcome, _) = event {
                deadzoneOutcome = outcome
                break
            }
        }
        let steady = try #require(deadzoneOutcome)
        #expect(steady.accepted)
        #expect(steady.action == .none)
        #expect(steady.playbackRate == 1.0)

        await session.close()
    }
}
