import Foundation

/// The way into a Watch Together room, which takes several requests. Only the newest attempt may
/// finish: one replaced by another room, or by signing out, stops and leaves no seat behind.
@MainActor
public final class RoomEntry {
    public struct Attempt: Sendable, Equatable {
        fileprivate let number: UInt64
    }

    private var newest: UInt64 = 0

    public init() {}

    /// Starts an attempt in place of any still running.
    public func begin() -> Attempt {
        newest += 1
        return Attempt(number: newest)
    }

    /// Stops any attempt still running.
    public func cancel() { newest += 1 }

    public func isCurrent(_ attempt: Attempt) -> Bool { attempt.number == newest }

    /// Fails with `cancelled` when `attempt` was replaced. Call it after every wait.
    public func check(_ attempt: Attempt) throws(PlexError) {
        guard isCurrent(attempt) else { throw .cancelled(operation: "Join Watch Together room") }
    }

    /// Connects `session` for `attempt`, and closes it again when the attempt was replaced meanwhile.
    public func connect(_ session: SyncPlaySession, for attempt: Attempt) async throws(PlexError) {
        try check(attempt)
        try await session.connect()
        guard isCurrent(attempt) else {
            await session.close()
            throw .cancelled(operation: "Join Watch Together room")
        }
    }
}
