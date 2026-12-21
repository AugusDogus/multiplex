import Foundation

/// SyncPlay `Set.ready { isReady }` is the player's automatic readiness signal: whether this
/// client has buffered enough media on a live room connection to play smoothly. It is never a
/// user toggle. `ReadyReporter` remembers the last value sent so the signal goes out once per
/// transition while connected, and again after any join, drop or reconnect.
public struct ReadyReporter: Sendable, Equatable {
    /// The `isReady` last sent on the current connection; `nil` until the first report.
    public private(set) var reported: Bool?

    public init() {}

    /// Whether the local player can keep playing smoothly: its item is loaded and it is not
    /// stalled waiting for media data.
    public static func isPlayerReady(isReadyToPlay: Bool, isBuffering: Bool) -> Bool {
        isReadyToPlay && !isBuffering
    }

    /// The `isReady` to send for `playerReady`, or `nil` when it repeats the last report or the
    /// room link is down. A down link forgets the last report so it is resent once reconnected.
    public mutating func next(playerReady: Bool, connected: Bool) -> Bool? {
        guard connected else {
            reported = nil
            return nil
        }
        guard reported != playerReady else { return nil }
        reported = playerReady
        return playerReady
    }

    /// Forgets the last report (room join, reconnect, failed send) so the next sample is sent.
    public mutating func reset() {
        reported = nil
    }
}
