import Foundation

/// Network delay to the SyncPlay server, measured from the pings both sides stamp. Milliseconds.
public struct Latency: Sendable, Equatable {
    /// The last round trip; the server needs it to judge its own delay.
    public private(set) var roundTripMs = 0.0
    private var averageMs = 0.0
    /// How old a frame is by the time it arrives.
    public private(set) var forwardMs = 0.0

    private static let averageWeight = 0.85
    /// A longer round trip is a clock change or a stale stamp, not a network.
    private static let maxRoundTripMs = 60_000.0

    public init() {}

    /// SyncPlay's own estimate: half the average round trip, plus any extra the server does not see.
    public mutating func measure(_ ping: [String: JSONValue]?, nowMs: UInt64) {
        guard let sent = Self.seconds(ping, "clientLatencyCalculation"), sent > 0,
              let server = Self.seconds(ping, "serverRtt")
        else { return }
        let roundTrip = Double(nowMs) - sent * 1000
        guard roundTrip >= 0, roundTrip <= Self.maxRoundTripMs else { return }
        roundTripMs = roundTrip
        averageMs = averageMs == 0 ? roundTrip : averageMs * Self.averageWeight + roundTrip * (1 - Self.averageWeight)
        forwardMs = averageMs / 2 + max(0, roundTrip - server * 1000)
    }

    /// The server's ping to echo, with our round trip once there is one.
    public func answer(_ ping: [String: JSONValue]?) -> [String: JSONValue]? {
        guard roundTripMs > 0 else { return ping }
        var answered = ping ?? [:]
        answered["clientRtt"] = .number(roundTripMs / 1000)
        return answered
    }

    private static func seconds(_ ping: [String: JSONValue]?, _ key: String) -> Double? {
        let value: Double? = switch ping?[key] {
        case let .number(value): value
        case let .integer(value): Double(value)
        default: nil
        }
        return value.flatMap { $0.isFinite && $0 >= 0 ? $0 : nil }
    }
}
