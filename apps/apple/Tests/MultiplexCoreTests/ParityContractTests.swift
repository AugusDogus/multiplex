import Foundation
import Testing
@testable import MultiplexCore

/// `spec/conformance/parity.contract.json`, loaded straight from the repo so Apple is checked
/// against the same cross-client contract as Web, Desktop, Android and consoles.
struct ParityContract: Decodable {
    struct EpisodeCodeVector: Decodable { let season: Int; let episode: Int; let expected: String }
    struct DurationVector: Decodable { let durationMs: Double; let expected: String }
    struct RemainingVector: Decodable { let durationMs: Double; let viewOffsetMs: Double; let expected: String }
    struct ItemCountVector: Decodable { let count: Int; let expected: String }

    struct Formatting: Decodable {
        let episodeCode: [EpisodeCodeVector]
        let duration: [DurationVector]
        let remainingTime: [RemainingVector]
        let itemCount: [ItemCountVector]
    }

    struct PlexTogether: Decodable {
        let liveBaseUrl: String
        let liveEndpoints: [String]
        let emulatorOnlyEndpoints: [String]
    }

    struct SyncPlayWireRules: Decodable {
        let liveAllowedTopLevelKeys: [String]
        let liveBannedTopLevelKeys: [String]
        let liveBannedStateFields: [String]
        let liveRequiredPostHelloFrames: [String]
    }

    struct Navigation: Decodable { let mobileTabs: [String] }

    struct Screens: Decodable { let apple: [String] }

    let formatting: Formatting
    let navigation: Navigation
    let plexTogether: PlexTogether
    let syncplayWire: SyncPlayWireRules
    let bannedLiveUiStrings: [String]
    let screens: Screens

    static let repoRoot = URL(fileURLWithPath: #filePath)
        .deletingLastPathComponent() // MultiplexCoreTests
        .deletingLastPathComponent() // Tests
        .deletingLastPathComponent() // apple
        .deletingLastPathComponent() // apps
        .deletingLastPathComponent() // repo root

    static func load() throws -> ParityContract {
        let file = repoRoot.appendingPathComponent("spec/conformance/parity.contract.json")
        return try JSONDecoder().decode(ParityContract.self, from: Data(contentsOf: file))
    }
}

/// SwiftUI cannot be built on Linux, so the tab bar is read from its source.
@Suite("Parity contract: navigation")
struct ParityNavigationTests {
    @Test func phoneTabsMatchTheContract() throws {
        let shell = try String(
            contentsOf: ParityContract.repoRoot.appendingPathComponent("apps/apple/Sources/MultiplexFeatures/MobileShell.swift"),
            encoding: .utf8
        )
        let tabs = shell.matches(of: /value: AppTab\.(\w+)/).map { $0.1.capitalized }
        #expect(tabs.count == Set(tabs).count)
        #expect(try Set(tabs) == Set(ParityContract.load().navigation.mobileTabs))
    }
}

@Suite("Parity contract: formatting")
struct ParityFormattingTests {
    @Test func episodeCodesMatchEveryVector() throws {
        let contract = try ParityContract.load()
        #expect(!contract.formatting.episodeCode.isEmpty)
        for vector in contract.formatting.episodeCode {
            #expect(MediaFormat.episodeCode(season: vector.season, episode: vector.episode) == vector.expected)
            let episode = try JSONDecoder().decode(MediaItem.self, from: Data(#"""
            {"ratingKey":"1","key":"/library/metadata/1","type":"episode","title":"Pilot","parentIndex":\#(vector.season),"index":\#(vector.episode)}
            """#.utf8))
            #expect(episode.episodeCode == vector.expected)
        }
    }

    @Test func durationsMatchEveryVector() throws {
        let contract = try ParityContract.load()
        #expect(!contract.formatting.duration.isEmpty)
        for vector in contract.formatting.duration {
            #expect(MediaFormat.duration(ms: vector.durationMs) == vector.expected, "durationMs \(vector.durationMs)")
        }
    }

    @Test func remainingTimeMatchesEveryVector() throws {
        let contract = try ParityContract.load()
        #expect(!contract.formatting.remainingTime.isEmpty)
        for vector in contract.formatting.remainingTime {
            #expect(
                MediaFormat.remaining(durationMs: vector.durationMs, viewOffsetMs: vector.viewOffsetMs) == vector.expected,
                "durationMs \(vector.durationMs) viewOffsetMs \(vector.viewOffsetMs)"
            )
        }
    }

    @Test func itemCountsMatchEveryVector() throws {
        let contract = try ParityContract.load()
        #expect(!contract.formatting.itemCount.isEmpty)
        for vector in contract.formatting.itemCount {
            #expect(MediaFormat.itemCount(vector.count) == vector.expected)
        }
    }

    @Test func libraryTitleSortIsAlphabeticalNotServerOrder() throws {
        func movie(_ key: String, _ title: String) throws -> MediaItem {
            try JSONDecoder().decode(MediaItem.self, from: Data(#"{"ratingKey":"\#(key)","key":"/k/\#(key)","type":"movie","title":"\#(title)"}"#.utf8))
        }
        let serverOrder = [try movie("1", "Zodiac"), try movie("2", "alien"), try movie("3", "Brick"), try movie("4", "Amélie")]
        #expect(LibrarySort.title.sorted(serverOrder).map(\.title) == ["alien", "Amélie", "Brick", "Zodiac"])
    }
}

@Suite("Parity contract: live SyncPlay wire")
struct ParitySyncPlayWireTests {
    static let room = "room-1"
    static let sourceUri = "server://machine-1/com.plexapp.plugins.library/library/metadata/42"

    static func object(_ frame: String) throws -> [String: Any] {
        let parsed = try JSONSerialization.jsonObject(with: Data(frame.utf8))
        guard let object = parsed as? [String: Any] else {
            throw PlexError.syncPlay(.undecodableFrame(reason: "outbound frame is not a JSON object: \(frame)"))
        }
        return object
    }

    /// Live Plex fake: answers Hello with Hello plus a counter-only State, and List with List.
    static func livePlex(_ frame: String) -> [String] {
        if frame.contains("\"Hello\"") {
            return [
                #"{"Hello":{"version":"1.6.4","username":"augie","room":{"name":"room-1"}}}"#,
                #"{"State":{"playstate":{"paused":true,"position":0},"ignoringOnTheFly":{"server":0}}}"#,
            ]
        }
        if frame.contains("\"List\"") { return [#"{"List":{"room-1":{"augie":{"isReady":true}}}}"#] }
        return []
    }

    @Test func livePlexHostsAreDetectedAndEverythingElseIsTheEmulator() {
        #expect(SyncPlayWire.detect(host: "syncplay.plex.tv") == .live)
        #expect(SyncPlayWire.detect(host: "sp2.plex.tv") == .live)
        #expect(SyncPlayWire.detect(host: "SP2.PLEX.TV") == .live)
        #expect(SyncPlayWire.detect(host: "us-east.syncplay.plex.services") == .live)
        #expect(SyncPlayWire.detect(host: "127.0.0.1") == .emulator)
        #expect(SyncPlayWire.detect(host: "localhost") == .emulator)
        #expect(SyncPlayWire.detect(host: "evilplex.tv") == .emulator)
        #expect(SyncPlayWire.detect(host: nil) == .emulator)
    }

    @Test func liveFramesUseOnlyAllowedKeysNoCommandIdAndDoSeekOnlyForSeeks() async throws {
        let contract = try ParityContract.load()
        let rules = contract.syncplayWire
        let clock = TestClock(10_000)
        let socket = FakeSocket(onSend: Self.livePlex)
        let options = SyncPlaySession.Options(
            url: builtIn("wss://syncplay.plex.tv/ws"),
            token: nil,
            room: Self.room,
            username: "augie",
            timeout: .seconds(2),
            liveness: .init(idlePingMs: 15_000, pongTimeoutMs: 5_000),
            sourceUri: Self.sourceUri
        )
        #expect(options.wire == .live)
        let session = SyncPlaySession(options: options, transport: socket, now: { clock.now() })
        try await session.connect()
        for await event in session.events { if case .seats = event { break } }

        try await session.setPaused(false, at: 30_000)
        try await session.setPaused(true, at: 31_000)
        try await session.seek(to: 60_000)

        // A stray Ping must never be answered with Pong on live Plex.
        await socket.deliver(#"{"Ping":1}"#)
        await socket.deliver(#"{"Set":{"ready":{"username":"augie","isReady":true}}}"#)
        for await event in session.events { if case .seats = event { break } }

        // Idle liveness probe on live Plex is List, which the server answers with List.
        clock.advance(by: 15_000)
        #expect(await session.pollLiveness() == .sendPing)
        #expect(await socket.sent.last == #"{"List":{}}"#)

        let sent = await socket.sent
        #expect(sent.count >= 7)
        var stateChanges: [[String: Any]] = []
        for frame in sent {
            let object = try Self.object(frame)
            #expect(object.count == 1, "one top-level key per frame: \(frame)")
            for key in object.keys {
                #expect(rules.liveAllowedTopLevelKeys.contains(key), "live frame key \(key) not allowed: \(frame)")
                #expect(!rules.liveBannedTopLevelKeys.contains(key), "live frame key \(key) is banned: \(frame)")
            }
            for field in rules.liveBannedStateFields {
                #expect(!frame.contains("\"\(field)\""), "live frame carries banned field \(field): \(frame)")
            }
            if let state = object["State"] as? [String: Any] {
                for field in rules.liveBannedStateFields { #expect(state[field] == nil) }
                let counters = state["ignoringOnTheFly"] as? [String: Any]
                if let client = counters?["client"] as? Int, client > 0 { stateChanges.append(state) }
            }
        }

        // Hello first, then exactly the required post-Hello frames (Set.file and List).
        #expect(try Self.object(sent[0])["Hello"] != nil)
        var postHello: [String] = []
        for frame in sent[1...2] {
            let object = try Self.object(frame)
            if object["List"] != nil { postHello.append("List") }
            if let set = object["Set"] as? [String: Any], let file = set["file"] as? [String: Any] {
                postHello.append("Set.file")
                let name = try #require(file["name"] as? String)
                let announced = try Self.object(name)
                #expect((announced["ads"] as? [String: Any])?["playing"] as? Bool == false)
                #expect(announced["uri"] as? String == Self.sourceUri)
            }
        }
        #expect(Set(postHello) == Set(rules.liveRequiredPostHelloFrames))
        #expect(postHello.count == rules.liveRequiredPostHelloFrames.count)
        #expect(sent[1] == #"{"Set":{"file":{"name":"{\"ads\":{\"playing\":false},\"uri\":\"\#(Self.sourceUri)\"}"}}}"#)

        // Play and pause never set doSeek; the seek does.
        let doSeeks = stateChanges.map { ($0["playstate"] as? [String: Any])?["doSeek"] as? Bool }
        #expect(doSeeks == [false, false, true])
        await session.close()
    }

    @Test func emulatorKeepsJSONPingPongAndNumberedClaims() async throws {
        let clock = TestClock(10_000)
        let socket = FakeSocket(onSend: { frame in
            frame.contains("\"Hello\"")
                ? [
                    #"{"Hello":{"version":"1.6.4","username":"augie","room":{"name":"room-1"}}}"#,
                    #"{"State":{"commandId":2,"playstate":{"paused":true,"position":10}}}"#,
                ]
                : []
        })
        let options = SyncPlaySession.Options(
            url: builtIn("ws://127.0.0.1:32401/syncplay"),
            token: "tok",
            room: Self.room,
            username: "augie",
            timeout: .seconds(2),
            liveness: .init(idlePingMs: 15_000, pongTimeoutMs: 5_000)
        )
        #expect(options.wire == .emulator)
        let session = SyncPlaySession(options: options, transport: socket, now: { clock.now() })
        try await session.connect()
        try await session.setPaused(false, at: 10_000)
        let play = try #require(await socket.sent.last)
        #expect(play.contains(#""commandId":3"#) && play.contains(#""doSeek":false"#))
        clock.advance(by: 15_000)
        #expect(await session.pollLiveness() == .sendPing)
        #expect(await socket.sent.last == #"{"Ping":25000}"#)
        await session.close()
    }
}

@Suite("Parity contract: Plex Together endpoints")
struct ParityTogetherTests {
    static let roomJSON = #"{"id":"room-1","title":"Movie Night","sourceUri":"server://machine-1/com.plexapp.plugins.library/library/metadata/42","users":[{"id":1,"title":"augie"},{"id":2,"title":"sam"}]}"#

    static func session(userID: Int = 1) -> PlexSession {
        PlexSession(user: PlexUser(id: userID, uuid: "uuid-\(userID)", username: "augie", title: "Augie", thumb: nil), token: "plex-token")
    }

    static func liveHTTP() -> FakeHTTP {
        FakeHTTP([
            "together.plex.tv/rooms": { request in
                HTTPResponse(status: request.method == .post ? 201 : 200, body: Data((request.method == .post ? roomJSON : #"{"rooms":[\#(roomJSON)]}"#).utf8))
            },
            "together.plex.tv/rooms/room-1": FakeHTTP.json(roomJSON),
            "together.plex.tv/rooms/room-1/invite": FakeHTTP.json("{}"),
        ])
    }

    static func room() throws -> Room {
        try JSONDecoder().decode(Room.self, from: Data(roomJSON.utf8))
    }

    @Test func everyLiveEndpointIsAPlexTogetherRequest() async throws {
        let contract = try ParityContract.load()
        let http = Self.liveHTTP()
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        #expect(ctx.endpoints.together.absoluteString.hasPrefix(contract.plexTogether.liveBaseUrl))
        let session = Self.session()
        let room = try Self.room()

        _ = try await Together.list(ctx, session: session)
        _ = try await Together.create(ctx, session: session, title: "Movie Night", source: try #require(room.source), invite: [2])
        _ = try await Together.get(ctx, session: session, id: "room-1")
        try await Together.invite(ctx, session: session, roomId: "room-1", users: [7, 9])
        try await Together.remove(ctx, session: session, id: "room-1")

        let requests = await http.requests
        let made = requests.map { "\($0.method.rawValue) \($0.url.path)" }
        let expected = contract.plexTogether.liveEndpoints.map { $0.replacingOccurrences(of: "{id}", with: "room-1") }
        #expect(made == expected)
        #expect(requests.allSatisfy { $0.headers["X-Plex-Token"] == "plex-token" })

        let invite = try #require(requests.first { $0.url.path == "/rooms/room-1/invite" })
        let body = try JSONSerialization.jsonObject(with: try #require(invite.body)) as? [String: Any]
        #expect(body?["users"] as? [Int] == [7, 9])
    }

    @Test func emulatorOnlyEndpointsAreNeverCalledOnLivePlex() async throws {
        let contract = try ParityContract.load()
        #expect(contract.plexTogether.emulatorOnlyEndpoints == ["POST /rooms/{id}/join", "POST /rooms/{id}/leave"])
        let http = Self.liveHTTP()
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        _ = try await Together.join(ctx, session: Self.session(), id: "room-1")
        try await Together.leave(ctx, session: Self.session(), id: "room-1")
        try await Together.invite(ctx, session: Self.session(), roomId: "room-1", users: [])
        let made = await http.requests.map { "\($0.method.rawValue) \($0.url.path)" }
        #expect(made == ["GET /rooms/room-1"])
    }

    @Test func hostDeletesTheRoomWhileGuestsOnlyCloseSyncPlayOnLivePlex() async throws {
        let room = try Self.room()
        #expect(WatchTogether.isHost(of: room, userID: 1))
        #expect(!WatchTogether.isHost(of: room, userID: 2))
        #expect(WatchTogether.departure(isHost: true, isEmulator: false) == .deleteRoom)
        #expect(WatchTogether.departure(isHost: true, isEmulator: true) == .deleteRoom)
        #expect(WatchTogether.departure(isHost: false, isEmulator: false) == .closeSocketOnly)
        #expect(WatchTogether.departure(isHost: false, isEmulator: true) == .leaveEmulatorRoom)

        let http = Self.liveHTTP()
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        try await Together.depart(ctx, session: Self.session(userID: 2), room: room, as: .closeSocketOnly)
        #expect(await http.requests.isEmpty)
        try await Together.depart(ctx, session: Self.session(), room: room, as: .deleteRoom)
        #expect(await http.requests.map { "\($0.method.rawValue) \($0.url.path)" } == ["DELETE /rooms/room-1"])
    }

    @Test func activeRoomStaysListedWhenPlexLeavesItOut() throws {
        let active = try Self.room()
        let other = try JSONDecoder().decode(Room.self, from: Data(#"{"id":"room-2","title":"Other","users":[]}"#.utf8))
        #expect(WatchTogether.listedRooms([other], active: active).map(\.id) == ["room-1", "room-2"])
        #expect(WatchTogether.listedRooms([other, active], active: active).map(\.id) == ["room-2", "room-1"])
        #expect(WatchTogether.listedRooms([other], active: nil).map(\.id) == ["room-2"])
    }

    /// Closing the player keeps the room open; only Leave Room leaves it.
    @Test func closingThePlayerNeverLeavesTheRoom() throws {
        let features = ParityContract.repoRoot.appendingPathComponent("apps/apple/Sources/MultiplexFeatures")
        let app = try String(contentsOf: features.appendingPathComponent("AppModel.swift"), encoding: .utf8)
        let start = try #require(app.range(of: "public func closePlayer() {"))
        let end = try #require(app.range(of: "\n    }", range: start.upperBound..<app.endIndex))
        let body = app[start.upperBound..<end.lowerBound]
        #expect(body.contains("room.detachPlayer()"))
        #expect(!body.contains("leave"))
    }

    @Test func hostStartUnlocksOnlyWhenEveryoneIsReady() {
        #expect(!WatchTogether.canStart(seats: []))
        #expect(!WatchTogether.canStart(seats: [Seat(username: "augie", isReady: true), Seat(username: "sam", isReady: nil)]))
        #expect(!WatchTogether.canStart(seats: [Seat(username: "augie", isReady: true), Seat(username: "sam", isReady: false)]))
        #expect(WatchTogether.canStart(seats: [Seat(username: "augie", isReady: true), Seat(username: "sam", isReady: true)]))
    }

    @Test func roomMediaResolvesAcrossEveryDiscoveredServerOrFailsClearly() throws {
        let room = try Self.room()
        let other = VerifiedServer(name: "Cabin", machineIdentifier: "machine-2", uri: builtIn("https://10-0-0-3.def.plex.direct:32400"), accessToken: "t2", local: false, relay: false)
        let resolved = try WatchTogether.resolveSource(of: room, in: [other, Fixtures.server]).get()
        #expect(resolved.server.machineIdentifier == "machine-1")
        #expect(resolved.source.key == "/library/metadata/42")

        guard case let .failure(missingServer) = WatchTogether.resolveSource(of: room, in: [other]),
              case let .roomMediaUnavailable(title, reason) = missingServer
        else {
            Issue.record("expected roomMediaUnavailable when no discovered server plays the room")
            return
        }
        #expect(title == "Movie Night" && reason.contains("machine-1"))

        let unnamed = try JSONDecoder().decode(Room.self, from: Data(#"{"id":"room-2","title":"Mystery","users":[]}"#.utf8))
        guard case .failure(.roomMediaUnavailable) = WatchTogether.resolveSource(of: unnamed, in: [Fixtures.server]) else {
            Issue.record("expected roomMediaUnavailable for a room without sourceUri")
            return
        }
    }
}

/// Plex Watch Together has no ready-up button: SyncPlay `Set.ready` reports the player's buffer
/// readiness automatically, and the roster only shows it.
@Suite("Watch Together readiness is automatic")
struct AutomaticReadinessTests {
    static let manualReadyCopy = ["I'm ready", "Not ready", "Mark ready", "tap to mark not ready"]
    static let manualReadyIdentifiers = ["onToggleReady", "toggleReady", "isLocalReady", "markReady", "markNotReady"]

    @Test func noScreenOffersAManualReadyToggleAndTheRosterShowsBufferState() {
        for screen in AppleScreen.allCases {
            for text in AppleScreenCopy.strings(for: screen) {
                for manual in Self.manualReadyCopy {
                    #expect(!text.contains(manual), "\(screen.rawValue) renders manual ready copy \"\(text)\"")
                }
            }
        }
        #expect(WatchTogetherCopy.seatReady == "Ready")
        #expect(WatchTogetherCopy.seatBuffering == "Buffering")
        let room = AppleScreenCopy.strings(for: .roomsActive)
        #expect(room.contains(WatchTogetherCopy.seatReady))
        #expect(room.contains(WatchTogetherCopy.seatBuffering))
    }

    @Test func appleSourcesHaveNoManualReadyToggle() throws {
        let sources = ParityContract.repoRoot.appendingPathComponent("apps/apple/Sources")
        let enumerator = try #require(FileManager.default.enumerator(at: sources, includingPropertiesForKeys: nil))
        var scanned = 0
        for case let file as URL in enumerator where file.pathExtension == "swift" {
            scanned += 1
            let text = try String(contentsOf: file, encoding: .utf8)
            for (offset, line) in text.split(separator: "\n", omittingEmptySubsequences: false).enumerated() {
                for manual in Self.manualReadyCopy where line.contains("\"\(manual)") {
                    Issue.record("\(file.lastPathComponent):\(offset + 1) renders manual ready copy \"\(manual)\"")
                }
                for identifier in Self.manualReadyIdentifiers where line.contains(identifier) {
                    Issue.record("\(file.lastPathComponent):\(offset + 1) still wires a manual ready toggle (\(identifier))")
                }
            }
        }
        #expect(scanned > 50)
    }

    @Test func roomRosterLabelsSeatsReadyOrBuffering() throws {
        let file = ParityContract.repoRoot.appendingPathComponent("apps/apple/Sources/MultiplexDesign/Primitives/MultiplexRoom.swift")
        let text = try String(contentsOf: file, encoding: .utf8)
        #expect(text.contains(#"case true?: return "Ready""#))
        #expect(text.contains(#"case false?: return "Buffering""#))
        #expect(!text.contains("Button(action: onToggle"))
    }

    @Test func roomModelDrivesSetReadyFromPlayerBufferState() throws {
        let file = ParityContract.repoRoot.appendingPathComponent("apps/apple/Sources/MultiplexFeatures/RoomModel.swift")
        let text = try String(contentsOf: file, encoding: .utf8)
        #expect(text.contains("player.controller.state.isPlayerReady"))
        #expect(text.contains("readyReporter.next(playerReady:"))
        #expect(text.contains("try await syncPlay.setReady(isReady)"))
    }

    @Test func playerReadinessNeedsALoadedItemThatIsNotBuffering() {
        #expect(!ReadyReporter.isPlayerReady(isReadyToPlay: false, isBuffering: false))
        #expect(!ReadyReporter.isPlayerReady(isReadyToPlay: false, isBuffering: true))
        #expect(!ReadyReporter.isPlayerReady(isReadyToPlay: true, isBuffering: true))
        #expect(ReadyReporter.isPlayerReady(isReadyToPlay: true, isBuffering: false))
    }
}

@Suite("Parity contract: banned live UI strings")
struct ParityBannedStringTests {
    @Test func everyAppleScreenIsSweptAndShowsNoBannedString() throws {
        let contract = try ParityContract.load()
        #expect(Set(AppleScreen.allCases.map(\.rawValue)) == Set(contract.screens.apple))
        for name in contract.screens.apple {
            let screen = try #require(AppleScreen(rawValue: name), "contract screen \(name) has no Apple state")
            let strings = AppleScreenCopy.strings(for: screen)
            #expect(!strings.isEmpty, "\(name) renders no copy")
            for text in strings {
                #expect(!text.isEmpty, "\(name) renders an empty string")
                for banned in contract.bannedLiveUiStrings {
                    #expect(!text.contains(banned), "\(name) renders banned \"\(banned)\" in \"\(text)\"")
                }
            }
        }
    }

    @Test func linkScreenNamesTheAddressAndSaysTheCodeIsCopied() throws {
        let address = AppleScreenCopy.linkAddress(try #require(URL(string: "https://plex.tv/link")))
        #expect(address == "plex.tv/link")
        #expect(AppleScreenCopy.linkPrompt(address: address) == "Enter this code at plex.tv/link")
        #expect(AppleScreenCopy.linkButton(address: address) == "Copy code & open plex.tv/link")
    }

    /// Progress is shown with a spinner or skeleton, never copy trailing off in an ellipsis.
    @Test func appleSourcesRenderNoEllipsisLoadingText() throws {
        let sources = ParityContract.repoRoot.appendingPathComponent("apps/apple/Sources")
        let enumerator = try #require(FileManager.default.enumerator(at: sources, includingPropertiesForKeys: nil))
        for case let file as URL in enumerator where file.pathExtension == "swift" {
            let text = try String(contentsOf: file, encoding: .utf8)
            for (offset, line) in text.split(separator: "\n", omittingEmptySubsequences: false).enumerated() {
                guard !line.drop(while: { $0 == " " }).hasPrefix("//") else { continue }
                // A word before the dots tells copy apart from a range such as "0"..."9".
                if line.range(of: #"\w(\.\.\.|…)""#, options: .regularExpression) != nil {
                    Issue.record("\(file.lastPathComponent):\(offset + 1) renders ellipsis text")
                }
            }
        }
    }

    @Test func roomErrorsAndInviteCopyAreHonest() throws {
        let contract = try ParityContract.load()
        #expect(WatchTogetherCopy.noFriends == "Add Plex friends at plex.tv to invite them to Watch Together.")
        let messages = [
            PlexError.roomMediaUnavailable(room: "Movie Night", reason: "it plays from a Plex server (machine-9) this account cannot reach").description,
            PlexError.homePinMalformed.description,
            PlexError.homePinRejected(profile: "Kids").description,
            PlexError.syncPlay(.notConnected(room: "Movie Night")).description,
        ]
        for message in messages {
            for banned in contract.bannedLiveUiStrings { #expect(!message.contains(banned)) }
        }
    }

    @Test func deepLinksParseIncomingRoomsOnly() throws {
        #expect(MultiplexDeepLink(url: try #require(URL(string: "multiplex://room/abc"))) == .room(id: "abc"))
        #expect(MultiplexDeepLink(url: try #require(URL(string: "https://multiplex.gg/room/abc"))) == .room(id: "abc"))
        #expect(MultiplexDeepLink(url: try #require(URL(string: "https://example.com/room/abc"))) == nil)
    }

    /// Source-level guard: no Apple source (Core, Design, Features, app shells) embeds a banned
    /// string, including the outbound `multiplex.gg` room link.
    @Test func appleSourcesContainNoBannedStrings() throws {
        let contract = try ParityContract.load()
        let sources = ParityContract.repoRoot.appendingPathComponent("apps/apple/Sources")
        let enumerator = try #require(FileManager.default.enumerator(at: sources, includingPropertiesForKeys: nil))
        var scanned = 0
        for case let file as URL in enumerator where file.pathExtension == "swift" {
            scanned += 1
            let text = try String(contentsOf: file, encoding: .utf8)
            for (offset, line) in text.split(separator: "\n", omittingEmptySubsequences: false).enumerated() {
                for banned in contract.bannedLiveUiStrings where line.contains(banned) {
                    Issue.record("\(file.lastPathComponent):\(offset + 1) contains banned \"\(banned)\"")
                }
            }
        }
        #expect(scanned > 50)
    }
}
