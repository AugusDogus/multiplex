/// How long jumps take on this device, in this video and from its server. The room does not wait, so a jump to where it is now lands
/// behind by that much, and has to aim ahead instead. Too far costs a moment of holding the picture,
/// too short costs another jump.
public struct JumpCosts: Sendable, Equatable {
    private static let remembered = 3
    /// How long loading takes varies.
    private static let marginMs: UInt64 = 500
    private static let maxLeadMs: UInt64 = 10_000

    /// What the last few jumps inside the buffer took. The player decodes from the keyframe before the
    /// place it goes to, which can take seconds and differs from place to place, so the longest counts.
    private var insideMs: [UInt64] = []
    /// How long the last jump out of the buffer waited for data, and then until it played.
    private var waitedMs: UInt64 = 0
    private var thenMs: UInt64 = 0

    public init() {}

    /// Until a jump inside the buffer has been timed, one that loaded tells.
    private var decodeMs: UInt64 { insideMs.max() ?? thenMs }

    public mutating func wentInside(_ ms: UInt64) {
        insideMs = insideMs.suffix(Self.remembered - 1) + [ms]
    }

    public mutating func wentOutside(waitedMs: UInt64, thenMs: UInt64) {
        self.waitedMs = waitedMs
        self.thenMs = thenMs
    }

    /// The video opened, which shows how slow the server is before any jump has. That takes several
    /// requests where a jump takes one.
    public mutating func opened(in ms: UInt64) {
        if waitedMs + thenMs == 0 { waitedMs = ms / 3 }
    }

    public func leadMs(loads: Bool) -> UInt64 {
        let near = DriftConfig.standard.hardSeekThresholdMs
        let tookMs = loads ? waitedMs + max(thenMs, decodeMs) : decodeMs
        // Where decoding is quick, a jump that lands a little short is put right from the buffer for free.
        let marginMs = decodeMs <= near ? 0 : min(Self.marginMs, tookMs / 2)
        // One that lands this close counts as in step, and closes the rest by speed.
        return tookMs <= near ? 0 : min(Self.maxLeadMs, tookMs + marginMs)
    }
}

/// What a player is doing right now, as far as a room is concerned.
public struct PlayerReading: Sendable, Equatable {
    public let positionMs: UInt64
    public let durationMs: UInt64?
    /// Opening, on its way to another place, or waiting for data. Its position says nothing then.
    public let isLoading: Bool
    /// Paused by somebody. A held picture is not.
    public let isPaused: Bool
    public let bufferedMs: [ClosedRange<UInt64>]

    public init(positionMs: UInt64, durationMs: UInt64?, isLoading: Bool, isPaused: Bool, bufferedMs: [ClosedRange<UInt64>]) {
        self.positionMs = positionMs
        self.durationMs = durationMs
        self.isLoading = isLoading
        self.isPaused = isPaused
        self.bufferedMs = bufferedMs
    }
}

/// One thing for the player to do.
public enum PlayerMove: Sendable, Equatable {
    case seek(toMs: UInt64)
    case play
    case pause
    case rate(Double)
    /// Stands the picture still, or goes on. Neither the room nor the viewer is told of a pause.
    case hold(Bool)
}

/// Carries out what a room says. The arbiter decides; how to get there without losing more time than
/// it wins is decided here. `nowMs` is the arbiter's clock throughout.
public struct RoomFollower: Sendable {
    /// A picture is always held for this long. For longer only while another jump would take as long.
    private static let maxHoldMs: UInt64 = 5_000
    /// How close to its end a video counts as finished.
    private static let endSlackMs: UInt64 = 500
    /// Before this a landing says nothing about how fast the buffer fills.
    private static let tooEarlyMs: UInt64 = 1_000
    /// How much of a buffer after a place makes it playable.
    private static let playableMs: UInt64 = 1_000

    private struct Jump {
        let atMs: UInt64
        let targetMs: UInt64
        /// Since when the player has had the data for it.
        var dataAtMs: UInt64?
        /// The buffer had only the beginning of the place, which says nothing about later jumps.
        var isPartlyBuffered = false
    }

    public var costs = JumpCosts()
    private let drift = DriftConfig.standard
    private var room: SyncplayOutcome?
    /// The jump under way, until the player goes on from where it went.
    private var jump: Jump?
    /// Playing on behind the room, and where the buffer ended when that began.
    private struct Behind { let sinceMs: UInt64, bufferedMs: UInt64 }
    private var behind: Behind?
    private var isHolding = false
    /// Not 1.0 while a nudge closes a small gap.
    public private(set) var rate = 1.0
    /// When the hold or the nudge under way is over.
    private var endsAtMs: UInt64?

    public init() {}

    /// When to call `settle` next: at once for as long as it takes a jump to land, or at that time.
    public enum Wait: Sendable, Equatable { case nothing, landing, until(ms: UInt64) }
    public var wait: Wait {
        if jump != nil || behind != nil { return .landing }
        return endsAtMs.map { .until(ms: $0) } ?? .nothing
    }

    /// Does what the room asks for in `outcome`.
    public mutating func follow(_ outcome: SyncplayOutcome, player: PlayerReading, nowMs: UInt64) -> [PlayerMove] {
        guard outcome.accepted else { return [] }
        let isCorrection = room?.commandID == outcome.commandID
        room = outcome
        let roomMs = outcome.projectedPositionMs(at: nowMs)
        switch outcome.action {
        case let .broadcast(_, paused, positionMs):
            return sent(to: positionMs, paused: paused, player: player, nowMs: nowMs)
        case let .hardSeek(target, paused):
            return paused ? stop(at: target) : go(to: roomMs, isCorrection: isCorrection, player: player, nowMs: nowMs)
        case let .softNudge(next, driftMs):
            if isHolding { return keepHolding(player, nowMs: nowMs) }
            // While it loads the player has no gap of its own to close: this one is the room's clock.
            return player.isLoading || jump != nil ? [] : nudge(next, driftMs: driftMs, nowMs: nowMs)
        case .none:
            return isHolding ? keepHolding(player, nowMs: nowMs) : []
        }
    }

    /// Joins the room where it is now: once its video has opened, or after its link was down.
    public mutating func rejoin(_ machine: SyncplayMachine, player: PlayerReading, nowMs: UInt64) -> [PlayerMove] {
        let roomMs = machine.projectedPositionMs(at: nowMs)
        let isUnderWay = jump != nil && room?.commandID == machine.commandID
        room = machine.told(.hardSeek(targetPositionMs: roomMs, paused: machine.paused))
        if machine.paused { return stop(at: roomMs) }
        return isUnderWay ? [] : go(to: roomMs, isCorrection: true, player: player, nowMs: nowMs)
    }

    /// Where to open the room's video again after it was lost: as far ahead as the room will be by then.
    public func reopening(_ machine: SyncplayMachine, durationMs: UInt64?, nowMs: UInt64) -> LivePlaybackSnapshot {
        let roomMs = machine.projectedPositionMs(at: nowMs) + (machine.paused ? 0 : costs.leadMs(loads: true))
        let lastMs = durationMs.map { $0 - min($0, Self.endSlackMs) } ?? .max
        return LivePlaybackSnapshot(positionMs: min(roomMs, lastMs), autoplay: !machine.paused)
    }

    /// Ends a hold or a nudge: the viewer, the room or something else is about to use the player.
    public mutating func end() -> [PlayerMove] {
        var moves: [PlayerMove] = []
        if rate != 1 { moves.append(.rate(1)) }
        if isHolding { moves.append(.hold(false)) }
        jump = nil
        behind = nil
        rate = 1
        isHolding = false
        endsAtMs = nil
        return moves
    }

    /// Looks whether a jump has landed, or a hold or a nudge is over. `wait` says when.
    public mutating func settle(_ player: PlayerReading, nowMs: UInt64) -> [PlayerMove] {
        if let endsAtMs, nowMs >= endsAtMs { return end() }
        guard let under = jump else { return player.isLoading ? [] : catchUp(player, nowMs: nowMs) }
        let dataAtMs = under.dataAtMs ?? (isBuffered(under.targetMs, player) ? nowMs : nil)
        jump?.dataAtMs = dataAtMs
        // Its clock can run for an instant before it stops to decode, so it has landed once it has moved.
        if player.isLoading || !(player.isPaused || player.positionMs > under.targetMs) { return [] }
        jump = nil
        let landedMs = max(nowMs, under.atMs), hadDataMs = dataAtMs ?? landedMs
        if under.isPartlyBuffered {
            // Neither quite inside the buffer nor out of it.
        } else if hadDataMs == under.atMs {
            costs.wentInside(landedMs - under.atMs)
        } else {
            costs.wentOutside(waitedMs: hadDataMs - under.atMs, thenMs: landedMs - hadDataMs)
        }
        guard let room, !room.paused, !player.isPaused else { return [] }
        let roomMs = room.projectedPositionMs(at: nowMs)
        if let held = hold(player, roomMs: roomMs, nowMs: nowMs) { return held }
        behind = Behind(sinceMs: nowMs, bufferedMs: bufferEnd(player))
        return catchUp(player, nowMs: nowMs)
    }

    /// Jumps after the room from behind it, inside the buffer if that reaches the room soon enough.
    private mutating func catchUp(_ player: PlayerReading, nowMs: UInt64) -> [PlayerMove] {
        guard let behind, let room else { return [] }
        let roomMs = room.projectedPositionMs(at: nowMs)
        guard roomMs > player.positionMs + drift.hardSeekThresholdMs, !isPastTheEnd(roomMs, player) else {
            self.behind = nil
            return []
        }
        let aimMs = roomMs + costs.leadMs(loads: false)
        if !isBuffered(aimMs, player), isAboutToReach(aimMs, since: behind, player: player, nowMs: nowMs) { return [] }
        return jumpAhead(of: roomMs, player: player, nowMs: nowMs)
    }

    /// Whether the buffer gets to `aimMs`, which moves on too, sooner than a new load would. That gives
    /// the buffer up.
    private func isAboutToReach(_ aimMs: UInt64, since behind: Behind, player: PlayerReading, nowMs: UInt64) -> Bool {
        let sinceMs = max(nowMs, behind.sinceMs) - behind.sinceMs, endMs = bufferEnd(player), loadMs = costs.leadMs(loads: true)
        if sinceMs < Self.tooEarlyMs { return true }
        // A segment comes as a whole, and the next one is on its way already.
        guard endMs > behind.bufferedMs else { return sinceMs < loadMs }
        guard endMs > behind.bufferedMs + sinceMs, aimMs + Self.playableMs > endMs else { return false }
        return (aimMs + Self.playableMs - endMs) * sinceMs / (endMs - behind.bufferedMs - sinceMs) < loadMs
    }

    private mutating func stop(at positionMs: UInt64) -> [PlayerMove] {
        [.pause] + end() + [.seek(toMs: positionMs)]
    }

    /// The viewer's own change, from which the room goes on.
    private mutating func sent(to positionMs: UInt64, paused: Bool, player: PlayerReading, nowMs: UInt64) -> [PlayerMove] {
        if paused { return stop(at: positionMs) }
        if player.isPaused, isThere(player, positionMs) { return end() + [.play] }
        let moves = end()
        return moves + [startJump(to: positionMs, player: player, nowMs: nowMs), .play]
    }

    private mutating func go(to roomMs: UInt64, isCorrection: Bool, player: PlayerReading, nowMs: UInt64) -> [PlayerMove] {
        // The room's clock runs on past the end; a finished video stays finished.
        if isPastTheEnd(roomMs, player) { return [] }
        // Going on after a pause, the player is there already or on its way. A seek would load that place again.
        if player.isPaused, isThere(player, roomMs) {
            let moves = end()
            if player.isLoading { jump = Jump(atMs: nowMs, targetMs: player.positionMs, dataAtMs: nil) }
            return moves + [.play]
        }
        // The jump under way says itself how far off it landed.
        if isCorrection, jump != nil { return [] }
        if isCorrection, !player.isPaused, !player.isLoading {
            if let held = hold(player, roomMs: roomMs, nowMs: nowMs) { return held }
            if player.positionMs < roomMs {
                behind = behind ?? Behind(sinceMs: nowMs, bufferedMs: bufferEnd(player))
                return catchUp(player, nowMs: nowMs)
            }
        }
        return jumpAhead(of: roomMs, player: player, nowMs: nowMs) + [.play]
    }

    /// Jumps as far ahead of the room as it will be once the player is there.
    private mutating func jumpAhead(of roomMs: UInt64, player: PlayerReading, nowMs: UInt64) -> [PlayerMove] {
        let moves = end()
        let inside = roomMs + costs.leadMs(loads: false)
        let target = isBuffered(inside, player) ? inside : roomMs + costs.leadMs(loads: true)
        let last = player.durationMs.map { max(roomMs, $0 - min($0, Self.endSlackMs)) } ?? .max
        return moves + [startJump(to: min(target, last), player: player, nowMs: nowMs)]
    }

    private mutating func startJump(to positionMs: UInt64, player: PlayerReading, nowMs: UInt64) -> PlayerMove {
        let isBuffered = isBuffered(positionMs, player)
        jump = Jump(
            atMs: nowMs, targetMs: positionMs, dataAtMs: isBuffered ? nowMs : nil,
            isPartlyBuffered: !isBuffered && player.bufferedMs.contains { $0.contains(positionMs) }
        )
        return .seek(toMs: positionMs)
    }

    /// Holds the picture until the room gets to where this player already is. That is exact and loads
    /// nothing, unlike a seek back. `nil` when the player is not ahead, or too far.
    private mutating func hold(_ player: PlayerReading, roomMs: UInt64, nowMs: UInt64) -> [PlayerMove]? {
        let longestMs = max(Self.maxHoldMs, costs.leadMs(loads: true))
        guard player.positionMs > roomMs + drift.softThresholdMs, player.positionMs - roomMs <= longestMs else { return nil }
        let moves = end()
        isHolding = true
        endsAtMs = nowMs + player.positionMs - roomMs
        return moves + [.hold(true)]
    }

    /// A tick during a hold only says anew how long that is.
    private mutating func keepHolding(_ player: PlayerReading, nowMs: UInt64) -> [PlayerMove] {
        guard let room, !player.isLoading else { return [] }
        let roomMs = room.projectedPositionMs(at: nowMs)
        guard player.positionMs > roomMs else { return end() }
        endsAtMs = nowMs + player.positionMs - roomMs
        return []
    }

    /// Closes a small gap by speed, which stays the same until that is done: see `steadyRate`.
    private mutating func nudge(_ next: Double, driftMs: Int64, nowMs: UInt64) -> [PlayerMove] {
        let steady = drift.steadyRate(next, holding: rate)
        endsAtMs = nowMs + drift.nudgeHoldMs(rate: steady, driftMs: driftMs)
        guard steady != rate else { return [] }
        rate = steady
        return [.rate(steady)]
    }

    private func isThere(_ player: PlayerReading, _ positionMs: UInt64) -> Bool {
        max(player.positionMs, positionMs) - min(player.positionMs, positionMs) <= drift.hardSeekThresholdMs
    }

    private func isPastTheEnd(_ roomMs: UInt64, _ player: PlayerReading) -> Bool {
        guard let end = player.durationMs.map({ $0 - min($0, Self.endSlackMs) }) else { return false }
        return roomMs >= end && player.positionMs >= end
    }

    /// Where the buffer that the player plays from ends.
    private func bufferEnd(_ player: PlayerReading) -> UInt64 {
        player.bufferedMs.first { $0.contains(player.positionMs) }?.upperBound ?? player.positionMs
    }

    private func isBuffered(_ positionMs: UInt64, _ player: PlayerReading) -> Bool {
        player.bufferedMs.contains { $0.contains(positionMs) && $0.contains(positionMs + Self.playableMs) }
    }
}
