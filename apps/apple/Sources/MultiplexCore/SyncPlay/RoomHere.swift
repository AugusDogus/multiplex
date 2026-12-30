import Foundation

/// Makes a room of what already plays here. The player goes on meanwhile, and nothing is asked of it but
/// its place.
public enum RoomHere {
    /// Where the player is.
    public struct Place: Sendable, Equatable {
        public let isPaused: Bool
        public let positionMs: UInt64

        public init(isPaused: Bool, positionMs: UInt64) {
            self.isPaused = isPaused
            self.positionMs = positionMs
        }
    }

    /// A room that has heard where it is, and the seat in it.
    public struct Opened: Sendable {
        public let room: Room
        public let seat: SyncPlaySession
    }

    /// Tells what a room says once it has heard where it is from what it said before: that it is at its
    /// beginning. That is still in line when the player begins to follow it, and must not move it.
    public struct News: Sendable {
        private var hasHeard = false

        public init() {}

        public mutating func isCurrent(_ event: SyncPlaySession.Event) -> Bool {
            guard case let .playback(outcome, _) = event else { return true }
            if case .broadcast = outcome.action { hasHeard = true }
            return hasHeard
        }
    }

    /// `nil` when `place` has none any more: the viewer has gone elsewhere. Then, and when anything fails,
    /// no room is left behind.
    /// - Parameter takeSeat: Takes a seat in the new room, not connected yet.
    @MainActor
    public static func open(
        in rooms: any RoomService,
        title: String,
        source: SourceURI,
        invite: [Int],
        takeSeat: (Room) throws(PlexError) -> SyncPlaySession,
        place: () -> Place?
    ) async throws(PlexError) -> Opened? {
        let room = try await rooms.create(title: title, source: source, invite: invite)
        var seat: SyncPlaySession?
        do throws(PlexError) {
            let taken = try takeSeat(room)
            seat = taken
            try await taken.connect()
            if let here = place() {
                try await taken.setPaused(here.isPaused, at: here.positionMs)
                return Opened(room: room, seat: taken)
            }
        } catch {
            await seat?.close()
            try? await rooms.leave(room.id)
            throw error
        }
        await seat?.close()
        try? await rooms.leave(room.id)
        return nil
    }
}
