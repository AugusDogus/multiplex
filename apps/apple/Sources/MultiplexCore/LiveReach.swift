/// How far a live stream can be skipped through, in milliseconds on the player's own clock. The
/// server keeps a channel from the moment it was opened.
public struct LiveReach: Sendable, Equatable {
    /// Less than this on one side is nowhere to skip to: a live stream's end moves in steps.
    static let leastSkipMs: UInt64 = 3_000
    /// Nearer than this to its end, a stream would run dry.
    static let slackMs: UInt64 = 1_000

    /// The oldest moment the server still has.
    public var oldestMs: UInt64 = 0
    /// The nearest to live this stream has played, which is as near as a skip goes.
    public private(set) var nearestMs: UInt64?

    public init() {}

    /// Notes that the stream plays `behindMs` behind its newest part.
    public mutating func played(behindMs: UInt64) {
        nearestMs = min(nearestMs ?? .max, max(Self.slackMs, behindMs))
    }

    /// Where a skip of `stepMs` from `positionMs` lands, `behindMs` behind live; `nil` when there is
    /// nowhere to go that way.
    public func skipped(from positionMs: UInt64, behindMs: UInt64, back: Bool, stepMs: UInt64) -> UInt64? {
        if back {
            guard positionMs >= oldestMs + Self.leastSkipMs else { return nil }
            return max(oldestMs, positionMs - min(positionMs, stepMs))
        }
        guard let nearestMs, behindMs >= nearestMs + Self.leastSkipMs else { return nil }
        return positionMs + min(stepMs, behindMs - nearestMs)
    }
}
