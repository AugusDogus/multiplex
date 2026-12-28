import Foundation

/// Drift reconciliation parameters shared with `spec/conformance/syncplay.vectors.json` (v2.1.0).
public struct DriftConfig: Sendable, Equatable, Codable {
    public let softThresholdMs: UInt64
    public let hardSeekThresholdMs: UInt64
    public let minRate: Double
    public let maxRate: Double
    public let pausedSeekThresholdMs: UInt64

    public init(
        softThresholdMs: UInt64 = 40,
        hardSeekThresholdMs: UInt64 = 400,
        minRate: Double = 0.97,
        maxRate: Double = 1.03,
        pausedSeekThresholdMs: UInt64 = 0
    ) {
        self.softThresholdMs = softThresholdMs
        self.hardSeekThresholdMs = hardSeekThresholdMs
        self.minRate = minRate
        self.maxRate = maxRate
        self.pausedSeekThresholdMs = pausedSeekThresholdMs
    }

    public static let standard = DriftConfig()

    /// Longest a soft nudge may hold a non-1.0x rate before the player returns to 1.0x.
    public var maxNudgeMs: UInt64 { UInt64(Double(hardSeekThresholdMs) / (maxRate - 1.0)) }

    /// The rate to nudge at when `current` is already set. The drift is measured anew every second, and
    /// AVPlayer loses 10 to 15 ms at each change of rate, as much as a nudge wins in one. So a rate that
    /// closes the drift stays until it is closed, unless a clearly faster correction is due.
    public func steadyRate(_ next: Double, holding current: Double) -> Double {
        let sameWay = (next - 1.0) * (current - 1.0) > 0
        return sameWay && abs(next - 1.0) - abs(current - 1.0) < 0.005 ? current : next
    }

    /// How long a nudge at `rate` should be held to close `driftMs`, bounded by `maxNudgeMs`.
    public func nudgeHoldMs(rate: Double, driftMs: Int64) -> UInt64 {
        let delta = abs(rate - 1.0)
        guard delta > 0 else { return 0 }
        return min(maxNudgeMs, UInt64(Double(driftMs.magnitude) / delta))
    }
}

/// `confirmed`: server-acknowledged state. `claimed`: optimistic local command awaiting the server.
public enum Authority: Sendable, Equatable {
    case confirmed
    case claimed
}

public enum SyncplayEvent: Sendable, Equatable {
    /// `localPositionMs` is the measured player position; when `nil`, drift is measured against
    /// the projected shared timeline.
    case remoteState(nowMs: UInt64, fromDeviceID: String?, commandID: UInt64, paused: Bool, positionMs: UInt64, localPositionMs: UInt64? = nil)
    case localSeek(nowMs: UInt64, positionMs: UInt64)
    case localPause(nowMs: UInt64, positionMs: UInt64)
    case localPlay(nowMs: UInt64, positionMs: UInt64)
}

public enum SyncplayAction: Sendable, Equatable {
    case none
    /// Drift between the soft and hard thresholds while playing: converge by rate, not by seeking.
    case softNudge(playbackRate: Double, driftMs: Int64)
    case hardSeek(targetPositionMs: UInt64, paused: Bool)
    case broadcast(commandID: UInt64, paused: Bool, positionMs: UInt64)

    /// Canonical action tag matching `spec/conformance/syncplay.vectors.json`.
    public var tag: String {
        switch self {
        case .none: "none"
        case .softNudge: "soft_nudge"
        case .hardSeek: "hard_seek"
        case .broadcast: "broadcast"
        }
    }
}

public enum RejectReason: Sendable, Equatable {
    case staleCommand
    case selfEcho
}

public struct SyncplayOutcome: Sendable, Equatable {
    public let accepted: Bool
    public let rejectReason: RejectReason?
    public let commandID: UInt64
    public let paused: Bool
    public let positionMs: UInt64
    public let playbackRate: Double
    public let action: SyncplayAction
    /// When the room was at `positionMs`.
    public let atMs: UInt64

    /// Where the room is by `nowMs`, however long this has waited.
    public func projectedPositionMs(at nowMs: UInt64) -> UInt64 {
        paused ? positionMs : positionMs + (nowMs - min(nowMs, atMs))
    }
}

/// Deterministic SyncPlay command arbiter and drift reconciler (conformance v2.1.0).
///
/// Lower ids are stale. An equal id while `claimed` is either our own echo (confirm, no seek)
/// or a peer winning the claim race (adopt theirs). An equal id while `confirmed` is a server
/// heartbeat: re-anchor and correct measured drift.
public struct SyncplayMachine: Sendable, Equatable {
    /// Snapshot of the last server-confirmed state, used to roll back unacknowledged local
    /// claims on disconnect or blackhole timeout so replayed room state is never rejected as stale.
    public struct ConfirmedState: Sendable, Equatable {
        public let commandID: UInt64
        public let paused: Bool
        public let positionMs: UInt64
        public let lastUpdateMs: UInt64
        public let playbackRate: Double
        public let lastSenderDeviceID: String?

        public init(
            commandID: UInt64,
            paused: Bool,
            positionMs: UInt64,
            lastUpdateMs: UInt64,
            playbackRate: Double,
            lastSenderDeviceID: String?
        ) {
            self.commandID = commandID
            self.paused = paused
            self.positionMs = positionMs
            self.lastUpdateMs = lastUpdateMs
            self.playbackRate = playbackRate
            self.lastSenderDeviceID = lastSenderDeviceID
        }
    }

    /// This connection's name in the room. The server's Hello can change it, see `joined(as:)`.
    public private(set) var localDeviceID: String
    public private(set) var commandID: UInt64
    public private(set) var paused: Bool
    public private(set) var positionMs: UInt64
    public private(set) var lastUpdateMs: UInt64
    public private(set) var playbackRate: Double = 1.0
    public private(set) var authority: Authority
    public private(set) var lastSenderDeviceID: String?
    public private(set) var lastConfirmed: ConfirmedState?
    public let drift: DriftConfig

    public init(
        localDeviceID: String,
        commandID: UInt64 = 0,
        paused: Bool = true,
        positionMs: UInt64 = 0,
        lastUpdateMs: UInt64,
        playbackRate: Double = 1.0,
        authority: Authority = .confirmed,
        drift: DriftConfig = .standard
    ) {
        self.localDeviceID = localDeviceID
        self.commandID = commandID
        self.paused = paused
        self.positionMs = positionMs
        self.lastUpdateMs = lastUpdateMs
        self.playbackRate = playbackRate
        self.authority = authority
        self.drift = drift
        self.lastConfirmed = authority == .confirmed
            ? ConfirmedState(
                commandID: commandID,
                paused: paused,
                positionMs: positionMs,
                lastUpdateMs: lastUpdateMs,
                playbackRate: playbackRate,
                lastSenderDeviceID: nil
            )
            : nil
    }

    /// Goes by the name the server gave this connection. It is not the one asked for when another
    /// device of the same person, or our own lost connection, still has that.
    public mutating func joined(as name: String) {
        localDeviceID = name
    }

    /// How long a claim waits for its receipt before a tick wins. The real server answers within its
    /// round trip; one that never will has dropped the claim, and the room is where the ticks say.
    public static let claimWaitMs: UInt64 = 2_000

    /// The claim goes out once more: from where the timeline is by now, and waiting anew.
    public mutating func sendAgain(at nowMs: UInt64) {
        positionMs = projectedPositionMs(at: nowMs)
        lastUpdateMs = nowMs
    }

    /// Gives up a claim that has waited `claimWaitMs`, so that it does not keep us apart. The room
    /// is at `commandID`; without one the counter stays used, so a late receipt never passes for the
    /// next claim's.
    public mutating func giveUpUnansweredClaim(at nowMs: UInt64, commandID room: UInt64?) {
        guard authority == .claimed, nowMs >= lastUpdateMs, nowMs - lastUpdateMs >= Self.claimWaitMs else { return }
        if let room {
            guard room <= commandID else { return }
            commandID = room
        }
        authority = .confirmed
    }

    /// Shared timeline position at `nowMs`, without mutating state.
    public func projectedPositionMs(at nowMs: UInt64) -> UInt64 {
        guard !paused else { return positionMs }
        let elapsed = nowMs >= lastUpdateMs ? nowMs - lastUpdateMs : 0
        return positionMs.addingReportingOverflow(elapsed).overflow ? .max : positionMs + elapsed
    }

    /// Rolls back an unacknowledged local `.claimed` state to the last server-confirmed state
    /// when a socket drops or times out, so replayed room state on reconnect is never rejected
    /// as stale. Returns `true` if a pending claim was rolled back.
    @discardableResult
    public mutating func rollbackUnacknowledgedClaim() -> Bool {
        guard authority == .claimed else { return false }
        if let confirmed = lastConfirmed {
            commandID = confirmed.commandID
            paused = confirmed.paused
            positionMs = confirmed.positionMs
            lastUpdateMs = confirmed.lastUpdateMs
            playbackRate = confirmed.playbackRate
            lastSenderDeviceID = confirmed.lastSenderDeviceID
        }
        authority = .confirmed
        return true
    }

    /// Clears and rolls back an unacknowledged local claim when a socket drops so reconnect adopts server state.
    public mutating func abandonClaim() {
        _ = rollbackUnacknowledgedClaim()
    }

    public mutating func apply(_ event: SyncplayEvent) -> SyncplayOutcome {
        switch event {
        case let .remoteState(nowMs, from, commandID, paused, positionMs, localPositionMs):
            applyRemote(nowMs: nowMs, from: from, commandID: commandID, paused: paused, positionMs: positionMs, localPositionMs: localPositionMs)
        case let .localSeek(nowMs, positionMs):
            applyLocal(nowMs: nowMs, paused: paused, positionMs: positionMs)
        case let .localPause(nowMs, positionMs):
            applyLocal(nowMs: nowMs, paused: true, positionMs: positionMs)
        case let .localPlay(nowMs, positionMs):
            applyLocal(nowMs: nowMs, paused: false, positionMs: positionMs)
        }
    }

    private mutating func applyRemote(
        nowMs: UInt64,
        from: String?,
        commandID incoming: UInt64,
        paused remotePaused: Bool,
        positionMs remote: UInt64,
        localPositionMs: UInt64?
    ) -> SyncplayOutcome {
        if incoming < commandID { return rejected(.staleCommand) }
        if incoming == commandID, authority == .claimed, from == localDeviceID {
            authority = .confirmed
            recordConfirmedSnapshot()
            return rejected(.selfEcho)
        }

        let local = localPositionMs ?? projectedPositionMs(at: nowMs)
        let driftMs: Int64 = remote >= local
            ? Int64(clamping: remote - local)
            : -Int64(clamping: local - remote)
        let absDrift = driftMs.magnitude

        let action: SyncplayAction
        var nextRate = 1.0
        if paused != remotePaused
            || (remotePaused && absDrift > drift.pausedSeekThresholdMs)
            || absDrift > drift.hardSeekThresholdMs {
            action = .hardSeek(targetPositionMs: remote, paused: remotePaused)
        } else if remotePaused || absDrift <= drift.softThresholdMs {
            action = .none
        } else {
            let proportional = 1.0 + (Double(driftMs) / Double(max(drift.hardSeekThresholdMs, 1))) * (drift.maxRate - 1.0)
            nextRate = min(max(proportional, drift.minRate), drift.maxRate)
            action = .softNudge(playbackRate: nextRate, driftMs: driftMs)
        }

        commandID = incoming
        paused = remotePaused
        positionMs = remote
        lastUpdateMs = nowMs
        playbackRate = nextRate
        authority = .confirmed
        lastSenderDeviceID = from
        recordConfirmedSnapshot()
        return outcome(accepted: true, reject: nil, action: action)
    }

    /// The position to answer a server tick with. The server adds network delay to whatever it is told,
    /// so echoing its own number back would run the room a little fast forever: a player following the
    /// room answers with where it really is. One still loading or far off echoes instead, so it catches
    /// up without dragging everyone else to it.
    public func reportedPositionMs(roomMs: UInt64, paused: Bool, measuredMs: UInt64?) -> UInt64 {
        guard !paused, let measuredMs else { return roomMs }
        let apart = measuredMs > roomMs ? measuredMs - roomMs : roomMs - measuredMs
        return apart > drift.hardSeekThresholdMs ? roomMs : measuredMs
    }

    private mutating func recordConfirmedSnapshot() {
        lastConfirmed = ConfirmedState(
            commandID: commandID,
            paused: paused,
            positionMs: positionMs,
            lastUpdateMs: lastUpdateMs,
            playbackRate: playbackRate,
            lastSenderDeviceID: lastSenderDeviceID
        )
    }

    private mutating func applyLocal(nowMs: UInt64, paused nextPaused: Bool, positionMs next: UInt64) -> SyncplayOutcome {
        commandID = commandID == .max ? .max : commandID + 1
        paused = nextPaused
        positionMs = next
        lastUpdateMs = nowMs
        playbackRate = 1.0
        authority = .claimed
        lastSenderDeviceID = localDeviceID
        return outcome(accepted: true, reject: nil, action: .broadcast(commandID: commandID, paused: paused, positionMs: positionMs))
    }

    private func rejected(_ reason: RejectReason) -> SyncplayOutcome {
        outcome(accepted: false, reject: reason, action: .none)
    }

    private func outcome(accepted: Bool, reject: RejectReason?, action: SyncplayAction) -> SyncplayOutcome {
        SyncplayOutcome(
            accepted: accepted,
            rejectReason: reject,
            commandID: commandID,
            paused: paused,
            positionMs: positionMs,
            playbackRate: playbackRate,
            action: action,
            atMs: lastUpdateMs
        )
    }

    /// The state as it is, to be reached by `action`.
    func told(_ action: SyncplayAction) -> SyncplayOutcome {
        outcome(accepted: true, reject: nil, action: action)
    }
}
