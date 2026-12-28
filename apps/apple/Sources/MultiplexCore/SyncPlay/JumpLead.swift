/// Aims the jumps that keep a player with a playing room. The room does not wait while a player gets
/// going again, so one that needs longer than the room's hard limit would land behind every time and
/// be sent on for good. Once a second jump in a row has missed, the next aim ahead by what it lost.
public struct JumpLead: Sendable {
    private static let maxLeadMs: Int64 = 5_000

    private var leadMs: Int64 = 0
    /// The room's command, and the jumps made under it since the player was last near enough.
    private var command: UInt64?
    private var jumps = 0

    public init() {}

    /// What to do about `outcome`, with a jump aimed ahead. `playerMs` is where the player is now, `nil`
    /// while it loads.
    public mutating func aim(_ outcome: SyncplayOutcome, playerMs: UInt64?) -> SyncplayAction {
        guard outcome.accepted else { return outcome.action }
        if outcome.paused || outcome.commandID != command {
            command = outcome.commandID
            jumps = 0
        }
        var jump: UInt64?
        if case let .hardSeek(target, _) = outcome.action { jump = target }
        if let playerMs {
            // The first jump may have had to fetch the video, which the next need not. How that one
            // lands says how quick the player itself is.
            if jumps >= 2 {
                let lostMs = Int64(clamping: outcome.positionMs) - Int64(clamping: playerMs)
                leadMs = min(max(leadMs + lostMs, 0), Self.maxLeadMs)
            }
            if jump == nil { jumps = 0 }
        }
        guard let jump, !outcome.paused else { return outcome.action }
        jumps += 1
        return .hardSeek(targetPositionMs: jump + UInt64(leadMs), paused: false)
    }
}
