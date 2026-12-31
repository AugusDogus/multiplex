/// A room in which nobody has a picture. Its clock runs on all the same, so that everybody would miss what
/// it passes. The rule is `standstill` in `spec/conformance/README.md`.
public enum Standstill: Sendable, Equatable {
    /// Somebody may have a picture.
    case someone
    /// Nobody has since `sinceMs`, when the room was at `positionMs`. `seenMs` and `seenAtMs` are where and
    /// when the room was seen last.
    case nobody(sinceMs: UInt64, positionMs: UInt64, seenMs: UInt64, seenAtMs: UInt64)

    /// Shorter than this, everybody is only loading after a jump.
    static let standsMs: UInt64 = 5_000
    /// Between two looks at the room, a difference of this much means that somebody moved it.
    static let movedMs: UInt64 = 2_000

    /// After anything that was heard of the room. A seat counts as without a picture only when it said so:
    /// Plex's own apps say that they are ready once, and never take it back.
    func next(ready: some Collection<Bool?>, room: SyncplayMachine, nowMs: UInt64) -> Standstill {
        // A paused room waits by itself.
        guard !ready.isEmpty, ready.allSatisfy({ $0 == false }), !room.paused else { return .someone }
        let roomMs = room.projectedPositionMs(at: nowMs)
        if case let .nobody(sinceMs, positionMs, seenMs, seenAtMs) = self {
            let expectedMs = seenMs + max(nowMs, seenAtMs) - seenAtMs
            if max(roomMs, expectedMs) - min(roomMs, expectedMs) <= Self.movedMs {
                return .nobody(sinceMs: sinceMs, positionMs: positionMs, seenMs: roomMs, seenAtMs: nowMs)
            }
        }
        return .nobody(sinceMs: nowMs, positionMs: roomMs, seenMs: roomMs, seenAtMs: nowMs)
    }

    /// Where a client takes the room back to when its own server was gone and its picture is there again;
    /// `nil` when somebody may have watched on, and it joins them where the room is.
    func goesBackTo(nowMs: UInt64) -> UInt64? {
        guard case let .nobody(sinceMs, positionMs, _, _) = self, nowMs >= sinceMs + Self.standsMs else { return nil }
        return positionMs
    }
}

/// How this seat gets through an outage of its own server. Until its picture runs again it neither follows
/// the room nor tells it a place, and it says that it is ready only once the room knows where it goes.
public struct RoomOutage: Sendable, Equatable {
    /// A picture that stands for this long is reason to ask whether the server is there.
    private static let doubtMs: UInt64 = 2_000

    public enum Step: Sendable, Equatable {
        case nothing
        /// Ask the server whether it is there.
        case asks
        /// The picture stands because the server is away.
        case stands
        /// The picture is there again: take the room back or join it, then call `end`.
        case runs
    }

    private enum Phase: Sendable, Equatable {
        case fine
        case waiting(sinceMs: UInt64, hasAsked: Bool)
        case still
        case returning
    }

    private var phase = Phase.fine

    public init() {}

    /// Whether the picture stands because of an outage, also when the server is back already.
    public var isStill: Bool { phase == .still }
    /// Whether this seat may say that it is ready, once it is.
    public var mayBeReady: Bool { phase != .still && phase != .returning }

    public mutating func look(hasPicture: Bool, isServerAway: Bool, nowMs: UInt64) -> Step {
        switch phase {
        case .returning:
            return .nothing
        case .still:
            guard hasPicture else { return .nothing }
            phase = .returning
            return .runs
        case .fine, .waiting:
            guard !hasPicture else {
                phase = .fine
                return .nothing
            }
            if isServerAway {
                phase = .still
                return .stands
            }
            guard case let .waiting(sinceMs, hasAsked) = phase else {
                phase = .waiting(sinceMs: nowMs, hasAsked: false)
                return .nothing
            }
            guard !hasAsked, nowMs >= sinceMs + Self.doubtMs else { return .nothing }
            phase = .waiting(sinceMs: sinceMs, hasAsked: true)
            return .asks
        }
    }

    /// The room knows where it goes.
    public mutating func end() { phase = .fine }
}
