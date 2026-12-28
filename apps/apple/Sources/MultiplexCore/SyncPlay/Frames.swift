import Foundation

/// Arbitrary JSON, for frame payloads the client carries but does not interpret.
public enum JSONValue: Codable, Sendable, Hashable {
    case null
    case bool(Bool)
    case integer(Int64)
    case number(Double)
    case string(String)
    case array([JSONValue])
    case object([String: JSONValue])

    public init(from decoder: any Decoder) throws {
        let container = try decoder.singleValueContainer()
        if container.decodeNil() { self = .null }
        else if let value = try? container.decode(Bool.self) { self = .bool(value) }
        else if let value = try? container.decode(Int64.self) { self = .integer(value) }
        else if let value = try? container.decode(Double.self) { self = .number(value) }
        else if let value = try? container.decode(String.self) { self = .string(value) }
        else if let value = try? container.decode([JSONValue].self) { self = .array(value) }
        else { self = .object(try container.decode([String: JSONValue].self)) }
    }

    public func encode(to encoder: any Encoder) throws {
        var container = encoder.singleValueContainer()
        switch self {
        case .null: try container.encodeNil()
        case let .bool(value): try container.encode(value)
        case let .integer(value): try container.encode(value)
        case let .number(value): try container.encode(value)
        case let .string(value): try container.encode(value)
        case let .array(value): try container.encode(value)
        case let .object(value): try container.encode(value)
        }
    }
}

/// Which SyncPlay dialect a socket speaks. Live Plex (`*.plex.tv`, `*.syncplay.plex.services`)
/// is standard SyncPlay 1.6.4: no `Ping`/`Pong` frames and no `commandId` in `State`. The local
/// emulator additionally speaks JSON `Ping`/`Pong` and numbered `commandId` claims.
public enum SyncPlayWire: Sendable, Equatable {
    case live
    case emulator

    /// Live for Plex SyncPlay hosts; every other host (loopback, LAN emulator) is the emulator.
    public static func detect(host: String?) -> SyncPlayWire {
        let host = (host ?? "").lowercased()
        let isPlex = host == "plex.tv" || host.hasSuffix(".plex.tv")
            || host == "syncplay.plex.services" || host.hasSuffix(".syncplay.plex.services")
        return isPlex ? .live : .emulator
    }
}

/// SyncPlay 1.6.4 frames as `together.plex.tv` / `syncplay.plex.tv` speak them.
/// Positions on the wire are seconds; the client core works in milliseconds.
public enum SyncPlayFrames {
    public static let protocolVersion = "1.6.4"

    public struct Playstate: Codable, Sendable, Equatable {
        public let paused: Bool
        public let position: Double
        public let doSeek: Bool?
        public let setBy: String?
    }

    /// SyncPlay "ignoring on the fly" counters. `server > 0` means the server applied a peer
    /// change we must acknowledge; `client > 0` acknowledges our own command.
    public struct OnTheFly: Codable, Sendable, Equatable {
        public let client: UInt64?
        public let server: UInt64?
    }

    public struct State: Codable, Sendable, Equatable {
        /// Multiplex/emulator extension; live `syncplay.plex.tv` sends counter-only frames.
        public let commandId: UInt64?
        public let playstate: Playstate
        public let ignoringOnTheFly: OnTheFly?
        /// The server's latency probe, echoed back in heartbeat replies.
        public let ping: [String: JSONValue]?

        public var serverAck: UInt64 { ignoringOnTheFly?.server ?? 0 }
        public var clientAck: UInt64 { ignoringOnTheFly?.client ?? 0 }

        public var positionMs: UInt64 {
            guard playstate.position.isFinite, playstate.position > 0 else { return 0 }
            return UInt64((playstate.position * 1000).rounded())
        }
    }

    public struct UserEvent: Codable, Sendable, Equatable {
        public struct Flags: Codable, Sendable, Equatable {
            public let joined: Bool?
            public let left: Bool?
        }
        public let event: Flags?
    }

    public struct ReadyState: Codable, Sendable, Equatable {
        public let username: String
        public let isReady: Bool?
    }

    public struct SetFrame: Codable, Sendable, Equatable {
        public let user: [String: UserEvent]?
        public let ready: ReadyState?
    }

    public struct Member: Codable, Sendable, Equatable {
        public let isReady: Bool?
    }

    public struct Hello: Codable, Sendable, Equatable {
        public struct RoomName: Codable, Sendable, Equatable { public let name: String }
        public let version: String
        public let username: String
        public let room: RoomName
    }

    public enum Inbound: Sendable, Equatable {
        case hello(Hello)
        case state(State)
        case set(SetFrame)
        case list([String: [String: Member]])
        case ping(JSONValue)
        case pong(JSONValue)
        case error(JSONValue)
    }

    private struct Envelope: Decodable {
        let hello: Hello?
        let state: State?
        let set: SetFrame?
        let list: [String: [String: Member]]?
        let ping: JSONValue?
        let pong: JSONValue?
        let error: JSONValue?

        enum CodingKeys: String, CodingKey {
            case hello = "Hello", state = "State", set = "Set", list = "List"
            case ping = "Ping", pong = "Pong", error = "Error"
        }

        init(from decoder: any Decoder) throws {
            let c = try decoder.container(keyedBy: CodingKeys.self)
            hello = try c.decodeIfPresent(Hello.self, forKey: .hello)
            state = try c.decodeIfPresent(State.self, forKey: .state)
            set = try c.decodeIfPresent(SetFrame.self, forKey: .set)
            list = try c.decodeIfPresent([String: [String: Member]].self, forKey: .list)
            // `decodeIfPresent` collapses JSON `null` to `nil` for optional `JSONValue`, which
            // would silently drop `{"Ping":null}`, `{"Pong":null}`, and `{"Error":null}` frames.
            ping = c.contains(.ping) ? try c.decode(JSONValue.self, forKey: .ping) : nil
            pong = c.contains(.pong) ? try c.decode(JSONValue.self, forKey: .pong) : nil
            error = c.contains(.error) ? try c.decode(JSONValue.self, forKey: .error) : nil
        }
    }

    public static func decode(_ raw: String) throws(PlexError) -> Inbound {
        let envelope: Envelope
        do {
            envelope = try JSONDecoder().decode(Envelope.self, from: Data(raw.utf8))
        } catch {
            throw .syncPlay(.undecodableFrame(reason: String(describing: error)))
        }
        if let hello = envelope.hello { return .hello(hello) }
        if let state = envelope.state { return .state(state) }
        if let set = envelope.set { return .set(set) }
        if let list = envelope.list { return .list(list) }
        if let ping = envelope.ping { return .ping(ping) }
        if let pong = envelope.pong { return .pong(pong) }
        if let error = envelope.error { return .error(error) }
        throw .syncPlay(.undecodableFrame(reason: "no known SyncPlay frame key"))
    }

    // MARK: Outbound

    private static func encode(_ value: JSONValue) throws(PlexError) -> String {
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.sortedKeys, .withoutEscapingSlashes]
        do {
            return String(decoding: try encoder.encode(value), as: UTF8.self)
        } catch {
            throw .syncPlay(.undecodableFrame(reason: "could not encode outbound frame: \(error)"))
        }
    }

    public static func hello(username: String, room: String) throws(PlexError) -> String {
        try encode(.object(["Hello": .object([
            "version": .string(protocolVersion),
            "username": .string(username),
            "room": .object(["name": .string(room)]),
        ])]))
    }

    /// Makes a claim the acknowledgement of a server change too, see `serverAck`.
    public struct Acknowledging: Sendable {
        public let server: UInt64
        public let ping: [String: JSONValue]?
    }

    private static func claimFields(_ counter: UInt64, paused: Bool, positionMs: UInt64, doSeek: Bool, nowMs: UInt64, _ answer: Acknowledging?) -> [String: JSONValue] {
        var counters: [String: JSONValue] = ["client": .integer(Int64(clamping: counter))]
        if let answer { counters["server"] = .integer(Int64(clamping: answer.server)) }
        var ping = answer?.ping ?? [:]
        ping["clientLatencyCalculation"] = .number(Double(nowMs) / 1000)
        return [
            "playstate": .object([
                "paused": .bool(paused),
                "position": .number(Double(positionMs) / 1000),
                "doSeek": .bool(doSeek),
            ]),
            "ignoringOnTheFly": .object(counters),
            "ping": .object(ping),
        ]
    }

    /// Emulator State claim: numbered `commandId` plus the matching client counter.
    public static func state(commandID: UInt64, paused: Bool, positionMs: UInt64, doSeek: Bool, nowMs: UInt64, answer: Acknowledging? = nil) throws(PlexError) -> String {
        var fields = claimFields(commandID, paused: paused, positionMs: positionMs, doSeek: doSeek, nowMs: nowMs, answer)
        fields["commandId"] = .integer(Int64(clamping: commandID))
        return try encode(.object(["State": .object(fields)]))
    }

    /// Live Plex State change: standard SyncPlay, so no `commandId`; the change is identified by
    /// the `ignoringOnTheFly.client` counter the server acknowledges.
    public static func liveState(clientCounter: UInt64, paused: Bool, positionMs: UInt64, doSeek: Bool, nowMs: UInt64, answer: Acknowledging? = nil) throws(PlexError) -> String {
        try encode(.object(["State": .object(claimFields(clientCounter, paused: paused, positionMs: positionMs, doSeek: doSeek, nowMs: nowMs, answer))]))
    }

    /// `Set.file` announcing what this peer plays, as Plex clients send it right after `Hello`:
    /// `name` is itself JSON, `{"ads":{"playing":false},"uri":"server://..."}`.
    public static func file(sourceUri: String) throws(PlexError) -> String {
        let name = try encode(.object([
            "ads": .object(["playing": .bool(false)]),
            "uri": .string(sourceUri),
        ]))
        return try encode(.object(["Set": .object(["file": .object(["name": .string(name)])])]))
    }

    /// Replies to a counter-only heartbeat or server change: echoes the server counter (0 for a
    /// plain tick) and the server's ping plus our latency stamp, as Plex clients do.
    public static func serverAck(
        _ server: UInt64,
        paused: Bool,
        positionMs: UInt64,
        ping: [String: JSONValue]?,
        nowMs: UInt64
    ) throws(PlexError) -> String {
        var echoed = ping ?? [:]
        echoed["clientLatencyCalculation"] = .number(Double(nowMs) / 1000)
        return try encode(.object(["State": .object([
            "playstate": .object([
                "paused": .bool(paused),
                "position": .number(Double(positionMs) / 1000),
                "doSeek": .bool(false),
            ]),
            "ignoringOnTheFly": .object(["client": .integer(0), "server": .integer(Int64(clamping: server))]),
            "ping": .object(echoed),
        ])]))
    }

    /// Emulator-only liveness probe; live Plex is probed with `List` instead.
    public static func ping(_ value: JSONValue) throws(PlexError) -> String {
        try encode(.object(["Ping": value]))
    }

    public static func ping(nowMs: UInt64) throws(PlexError) -> String {
        try ping(.integer(Int64(clamping: nowMs)))
    }

    /// Emulator-only reply to an inbound `Ping`.
    public static func pong(_ value: JSONValue) throws(PlexError) -> String {
        try encode(.object(["Pong": value]))
    }

    public static func ready(_ isReady: Bool) throws(PlexError) -> String {
        try encode(.object(["Set": .object(["ready": .object(["isReady": .bool(isReady)])])]))
    }

    public static func list() throws(PlexError) -> String {
        try encode(.object(["List": .object([:])]))
    }
}
