import Foundation
@testable import MultiplexCore

/// Routes requests by path to canned responses and records what was sent.
actor FakeHTTP: HTTPTransport {
    typealias Route = @Sendable (HTTPRequest) -> HTTPResponse

    private let routes: [String: Route]
    private(set) var requests: [HTTPRequest] = []

    init(_ routes: [String: Route]) {
        self.routes = routes
    }

    func send(_ request: HTTPRequest, operation: String) async throws(PlexError) -> HTTPResponse {
        requests.append(request)
        let key = "\(request.url.host ?? "")\(request.url.path)"
        guard let route = routes[key] else {
            throw .transport(operation: operation, url: request.url.absoluteString, reason: "no fake route for \(key)")
        }
        return route(request)
    }

    static func json(_ text: String, status: Int = 200) -> Route {
        { _ in HTTPResponse(status: status, body: Data(text.utf8)) }
    }
}

/// In-memory WebSocket: the test scripts inbound frames; outbound frames are recorded.
actor FakeSocket: WebSocketConnection, WebSocketTransport {
    private var inbox: [String] = []
    private var waiters: [CheckedContinuation<String?, Never>] = []
    private(set) var sent: [String] = []
    private(set) var connectedURL: URL?
    private(set) var isClosed = false
    private let onSend: @Sendable (String) -> [String]

    /// `onSend` returns frames the fake server answers with.
    init(onSend: @escaping @Sendable (String) -> [String] = { _ in [] }) {
        self.onSend = onSend
    }

    func connect(url: URL, headers: [String: String]) async throws(PlexError) -> any WebSocketConnection {
        connectedURL = url
        return self
    }

    func send(text: String) async throws(PlexError) {
        sent.append(text)
        for reply in onSend(text) { deliver(reply) }
    }

    func deliver(_ frame: String) {
        if waiters.isEmpty { inbox.append(frame) } else { waiters.removeFirst().resume(returning: frame) }
    }

    func receive() async throws(PlexError) -> WebSocketMessage {
        if !inbox.isEmpty { return .text(inbox.removeFirst()) }
        if isClosed { throw .transport(operation: "Receive", url: "fake", reason: "closed") }
        let next = await withCheckedContinuation { (continuation: CheckedContinuation<String?, Never>) in
            waiters.append(continuation)
        }
        guard let next else { throw .transport(operation: "Receive", url: "fake", reason: "closed") }
        return .text(next)
    }

    func close() async {
        isClosed = true
        for waiter in waiters { waiter.resume(returning: nil) }
        waiters.removeAll()
    }
}

/// Multi-connection WebSocket transport for reconnect and blackhole tests: hands out a fresh
/// `FakeSocket` on every `connect()` call and records every opened connection.
actor ScriptedSocketTransport: WebSocketTransport {
    private let makeSocket: @Sendable (Int) -> FakeSocket
    private(set) var connections: [FakeSocket] = []

    init(makeSocket: @escaping @Sendable (Int) -> FakeSocket) {
        self.makeSocket = makeSocket
    }

    func connect(url: URL, headers: [String: String]) async throws(PlexError) -> any WebSocketConnection {
        let index = connections.count
        let socket = makeSocket(index)
        connections.append(socket)
        return try await socket.connect(url: url, headers: headers)
    }
}

/// Thread-safe manual clock for deterministic SyncPlay tests.
final class TestClock: @unchecked Sendable {
    private let lock = NSLock()
    private var currentMs: UInt64

    init(_ startMs: UInt64 = 10_000) {
        self.currentMs = startMs
    }

    func now() -> UInt64 {
        lock.lock()
        defer { lock.unlock() }
        return currentMs
    }

    func advance(by deltaMs: UInt64) {
        lock.lock()
        defer { lock.unlock() }
        currentMs += deltaMs
    }
}

/// Thread-safe mutable box for injecting measured player positions in tests.
final class TestPositionBox: @unchecked Sendable {
    private let lock = NSLock()
    private var value: UInt64?

    init(_ initial: UInt64? = nil) {
        self.value = initial
    }

    func get() -> UInt64? {
        lock.lock()
        defer { lock.unlock() }
        return value
    }

    func set(_ positionMs: UInt64?) {
        lock.lock()
        defer { lock.unlock() }
        value = positionMs
    }
}

enum Fixtures {
    static let identity = ClientIdentity(clientIdentifier: "test-client", platform: "iOS", device: "iPhone")

    static let server = VerifiedServer(
        name: "Home",
        machineIdentifier: "machine-1",
        uri: builtIn("https://10-0-0-2.abc.plex.direct:32400"),
        accessToken: "server-token",
        local: true,
        relay: false
    )

    static func item(
        type: String,
        key: String = "/library/metadata/1",
        container: String?,
        videoCodec: String? = nil,
        audioCodec: String? = nil,
        width: Int? = nil,
        duration: Double? = 1000,
        partKey: String = "/library/parts/1/file"
    ) throws -> MediaItem {
        var part: [String: Any] = ["key": partKey]
        if let container { part["container"] = container }
        var media: [String: Any] = ["Part": [part]]
        if let videoCodec { media["videoCodec"] = videoCodec }
        if let audioCodec { media["audioCodec"] = audioCodec }
        if let width { media["width"] = width; media["height"] = width * 9 / 16 }
        var json: [String: Any] = ["ratingKey": "1", "key": key, "type": type, "title": "Fixture", "Media": [media]]
        if let duration { json["duration"] = duration }
        let data = try JSONSerialization.data(withJSONObject: json)
        return try JSONDecoder().decode(MediaItem.self, from: data)
    }

    static func makeTestItem(
        ratingKey: String = "1",
        partID: Int = 1,
        title: String = "Test Movie",
        container: String = "mp4",
        videoCodec: String = "h264",
        videoProfile: String? = nil,
        audioCodec: String = "aac",
        width: Int = 1920,
        height: Int = 1080,
        duration: Double = 6_000_000,
        streams: [[String: Any]]? = nil
    ) throws -> MediaItem {
        var part: [String: Any] = [
            "id": partID,
            "key": "/library/parts/\(partID)/file",
            "container": container,
        ]
        if let streams {
            part["Stream"] = streams
        }
        var media: [String: Any] = [
            "videoCodec": videoCodec,
            "audioCodec": audioCodec,
            "width": width,
            "height": height,
            "Part": [part],
        ]
        if let videoProfile { media["videoProfile"] = videoProfile }
        let json: [String: Any] = [
            "ratingKey": ratingKey,
            "key": "/library/metadata/\(ratingKey)",
            "type": "movie",
            "title": title,
            "duration": duration,
            "Media": [media],
        ]
        return try JSONDecoder().decode(MediaItem.self, from: JSONSerialization.data(withJSONObject: json))
    }
}
