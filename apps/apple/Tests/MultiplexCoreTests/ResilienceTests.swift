import Foundation
#if canImport(FoundationNetworking)
import FoundationNetworking
#endif
import Testing
@testable import MultiplexCore

/// Answers each request with the next scripted response, then repeats the last one.
private actor ScriptedHTTP: HTTPTransport {
    private var responses: [Result<HTTPResponse, PlexError>]
    private(set) var count = 0

    init(_ responses: [Result<HTTPResponse, PlexError>]) {
        self.responses = responses
    }

    func send(_ request: HTTPRequest, operation: String) async throws(PlexError) -> HTTPResponse {
        count += 1
        let next = responses.count > 1 ? responses.removeFirst() : responses[0]
        return try next.get()
    }
}

/// Accepts a request and never answers it.
private final class SilentProtocol: URLProtocol {
    override class func canInit(with request: URLRequest) -> Bool { true }
    override class func canonicalRequest(for request: URLRequest) -> URLRequest { request }
    override func startLoading() {}
    override func stopLoading() {}
}

@Suite("Recovering from one failure")
struct ResilienceTests {
    private static func ok(_ json: String) -> Result<HTTPResponse, PlexError> {
        .success(HTTPResponse(status: 200, body: Data(json.utf8)))
    }

    private static let pending = #"{"id":42,"code":"WXYZ","authToken":null,"expiresAt":"2999-01-01T00:00:00Z"}"#
    private static let claimed = #"{"id":42,"code":"WXYZ","authToken":"user-token","expiresAt":"2999-01-01T00:00:00Z"}"#
    private static let pin = Pin(id: 42, code: "WXYZ", authToken: nil, expiresAt: nil)

    @Test func aLostOrFailedPollKeepsTheSameSignInCode() async throws {
        let http = ScriptedHTTP([
            Self.ok(Self.pending),
            .failure(.transport(operation: "Check Plex PIN", url: "https://plex.tv", reason: "connection lost")),
            .success(HTTPResponse(status: 503, body: Data())),
            Self.ok(Self.claimed),
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        let token = try await PlexAuth.waitForToken(ctx, pin: Self.pin, interval: .milliseconds(1))
        #expect(token == "user-token")
        #expect(await http.count == 4)
    }

    @Test func aRefusedPollStillEndsSignIn() async {
        let http = ScriptedHTTP([.success(HTTPResponse(status: 404, body: Data()))])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        await #expect(throws: PlexError.self) {
            try await PlexAuth.waitForToken(ctx, pin: Self.pin, interval: .milliseconds(1))
        }
        #expect(await http.count == 1)
    }

    @Test func pollsThatNeverRecoverFailAtTheDeadline() async {
        let http = ScriptedHTTP([.success(HTTPResponse(status: 503, body: Data()))])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        await #expect(throws: PlexError.self) {
            try await PlexAuth.waitForToken(ctx, pin: Self.pin, interval: .milliseconds(1), timeout: .milliseconds(20))
        }
    }

    @Test func cancellingARequestInFlightIsNotANetworkFailure() async throws {
        let configuration = URLSessionConfiguration.ephemeral
        configuration.protocolClasses = [SilentProtocol.self]
        let transport = URLSessionHTTPTransport(session: URLSession(configuration: configuration))
        let request = HTTPRequest(method: .get, url: try #require(URL(string: "https://plex.tv/api/v2/pins/1")))
        let task = Task { () -> PlexError? in
            do throws(PlexError) {
                _ = try await transport.send(request, operation: "Check Plex PIN")
                return nil
            } catch {
                return error
            }
        }
        try await Task.sleep(for: .milliseconds(100))
        task.cancel()
        #expect(await task.value == .cancelled(operation: "Check Plex PIN"))
    }

    private static func queued(_ entry: String) -> Result<HTTPResponse, PlexError> {
        ok(#"{"MediaContainer":{"DownloadQueueItem":[\#(entry)]}}"#)
    }

    @Test @MainActor func aDownloadOutlivesAMissedCheckWhileTheServerConvertsIt() async throws {
        let http = ScriptedHTTP([
            Self.queued(#"{"id":20,"status":"processing","TranscodeSession":{"progress":40.0}}"#),
            .success(HTTPResponse(status: 503, body: Data())),
            .failure(.transport(operation: "Check the offline copy", url: "https://plex", reason: "timed out")),
            Self.queued(#"{"id":20,"status":"available"}"#),
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        var progress: [Double] = []
        let outcome = try await OfflineConversion(queue: 2, id: 20, isAudio: false)
            .outcome(ctx, Fixtures.server, interval: .milliseconds(1)) { progress.append($0) }
        #expect(outcome == .ready)
        #expect(progress == [0.4])
    }

    @Test func aDownloadStopsWaitingForAServerThatIsGone() async {
        let http = ScriptedHTTP([.success(HTTPResponse(status: 503, body: Data()))])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        await #expect(throws: PlexError.self) {
            try await OfflineConversion(queue: 2, id: 20, isAudio: false)
                .outcome(ctx, Fixtures.server, interval: .milliseconds(1), patience: .milliseconds(20)) { _ in }
        }
        #expect(await http.count > 1)
    }

    /// SwiftUI cancels what a page was loading when the viewer goes back.
    @Test func leavingAPageBeforeItLoadsShowsNoBanner() {
        #expect(PlexError.cancelled(operation: "Load item 7").notice() == nil)
        #expect(PlexError.cancelled(operation: "Load item 7").notice(after: "Could not find an episode.") == nil)
        let failure = PlexError.httpStatus(operation: "Load item 7", url: "https://plex.tv/x", status: 500)
        #expect(failure.notice() == Problem(failure.userFacingMessage, details: failure.description, isPassing: true))
        #expect(failure.notice(after: "Could not find an episode.")?.message == "Could not find an episode. \(failure.userFacingMessage)")
    }

    @Test func leavingDuringAReconnectClosesTheNewSocket() async throws {
        let state = #"{"State":{"commandId":1,"playstate":{"paused":true,"position":0}}}"#
        let transport = ScriptedSocketTransport { index in
            FakeSocket { frame in
                guard frame.contains("\"Hello\"") else { return [] }
                let hello = #"{"Hello":{"username":"augie","version":"1.6.4","room":{"name":"room-1"}}}"#
                return index == 0 ? [hello, state] : [hello]
            }
        }
        let session = SyncPlaySession(
            options: .init(url: try #require(URL(string: "ws://fake/ws")), token: "t", room: "room-1", username: "augie"),
            transport: transport
        )
        try await session.connect()
        let rejoining = Task { try? await session.reconnect() }
        while await transport.connections.count < 2 { try await Task.sleep(for: .milliseconds(1)) }
        let second = await transport.connections[1]
        while await second.sent.isEmpty { try await Task.sleep(for: .milliseconds(1)) }

        await session.close()
        await second.deliver(state)
        _ = await rejoining.value
        #expect(await !session.isOpen)
        #expect(await second.isClosed)
    }

    /// Opening a second room, or signing out, while the first is still connecting.
    @Test(arguments: [true, false]) @MainActor func aRoomReplacedWhileJoiningKeepsNoSeat(byAnotherRoom: Bool) async throws {
        let hello = #"{"Hello":{"username":"augie","version":"1.6.4","room":{"name":"room-1"}}}"#
        let state = #"{"State":{"commandId":1,"playstate":{"paused":true,"position":0}}}"#
        let transport = ScriptedSocketTransport { _ in FakeSocket { $0.contains("\"Hello\"") ? [hello] : [] } }
        func session(_ room: String) throws -> SyncPlaySession {
            SyncPlaySession(
                options: .init(url: try #require(URL(string: "ws://fake/ws")), token: "t", room: room, username: "augie"),
                transport: transport
            )
        }
        let entry = RoomEntry()
        let first = try session("room-1")
        let attempt = entry.begin()
        let joining = Task { @MainActor () async -> PlexError? in
            do throws(PlexError) {
                try await entry.connect(first, for: attempt)
                return nil
            } catch {
                return error
            }
        }
        while await transport.connections.isEmpty { try await Task.sleep(for: .milliseconds(1)) }
        let firstSocket = await transport.connections[0]

        if byAnotherRoom {
            let second = try session("room-2")
            let newer = entry.begin()
            let joiningSecond = Task { @MainActor in try await entry.connect(second, for: newer) }
            while await transport.connections.count < 2 { try await Task.sleep(for: .milliseconds(1)) }
            await transport.connections[1].deliver(state)
            try await joiningSecond.value
            #expect(await second.isOpen)
            await second.close()
        } else {
            entry.cancel()
        }
        await firstSocket.deliver(state)
        #expect(await joining.value == .cancelled(operation: "Join Watch Together room"))
        #expect(await !first.isOpen)
        #expect(await firstSocket.isClosed)
        await first.close()
    }

    @Test func anItemMultiplexCannotReadDoesNotHideTheOthers() async throws {
        let http = FakeHTTP([
            "10-0-0-2.abc.plex.direct/library/sections/1/all": FakeHTTP.json(#"""
            {"MediaContainer":{"Metadata":[{"ratingKey":"1","key":"/k/1","type":"movie","guid":"plex://movie/1"},{"ratingKey":"2","key":"/k/2","type":"movie","guid":"plex://movie/2","title":"Heat"}]}}
            """#),
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        let movies = Library(kind: .movies, section: LibrarySection(key: "1", type: "movie", title: "Movies"), items: [])
        let found = await LibraryClient.withTitles(ctx, Fixtures.server, [movies], guids: ["plex://movie/1", "plex://movie/2"]).libraries
        #expect(found.flatMap(\.items).map(\.title) == ["Heat"])
    }

    @Test func oneLibraryThatFailsLeavesTheOthers() async {
        let pms = "10-0-0-2.abc.plex.direct"
        func context(movies: Int) -> PlexContext {
            PlexContext(endpoints: .live, identity: Fixtures.identity, transport: FakeHTTP([
                "\(pms)/library/sections/1/all": FakeHTTP.json(#"{"MediaContainer":{"Metadata":[{"ratingKey":"1","key":"/k/1","type":"movie","title":"Heat","guid":"plex://movie/1"}]}}"#, status: movies),
                "\(pms)/library/sections/2/all": FakeHTTP.json(#"{"MediaContainer":{"Metadata":[{"ratingKey":"2","key":"/k/2","type":"show","title":"Orbital","guid":"plex://show/2"}]}}"#),
            ]))
        }
        let libraries = [
            Library(kind: .movies, section: LibrarySection(key: "1", type: "movie", title: "Movies"), items: []),
            Library(kind: .tv, section: LibrarySection(key: "2", type: "show", title: "TV"), items: []),
        ]
        let guids: Set<String> = ["plex://movie/1", "plex://show/2"]
        let whole = await LibraryClient.withTitles(context(movies: 200), Fixtures.server, libraries, guids: guids)
        #expect(whole.libraries.map { $0.items.map(\.title) } == [["Heat"], ["Orbital"]] && whole.failures.isEmpty)

        let partial = await LibraryClient.withTitles(context(movies: 500), Fixtures.server, libraries, guids: guids)
        #expect(partial.libraries.map { $0.items.map(\.title) } == [[], ["Orbital"]])
        #expect(partial.failures.map(\.title) == ["Movies"])

        // Looking again keeps what the failed library showed before.
        let again = await LibraryClient.withTitles(context(movies: 500), Fixtures.server, whole.libraries, guids: guids)
        #expect(again.libraries == whole.libraries)
    }

    @Test func aTrackChangeCoversEveryPartOfTheFile() async throws {
        let http = FakeHTTP(["10-0-0-2.abc.plex.direct/library/parts/55": FakeHTTP.json("{}")])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        try await LibraryClient.selectStreams(ctx, Fixtures.server, partID: 55, audioStreamID: 3)
        #expect(await http.requests.first?.url.query?.contains("allParts=1") == true)
    }

    @Test(arguments: ["00:01:, --> 00:02:00", "00:01:. --> 00:02:00", "18446744073709551615:00:01 --> 18446744073709551615:00:02"])
    func aMalformedSubtitleTimeIsSkipped(line: String) {
        let cues = SubtitleParser.parse("1\n\(line)\nLost\n\n2\n00:00:05,000 --> 00:00:07,000\nKept\n")
        #expect(cues.map(\.text) == ["Kept"])
    }
}
