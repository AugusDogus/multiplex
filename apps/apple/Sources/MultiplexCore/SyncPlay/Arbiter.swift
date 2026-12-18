import Foundation

/// Drift reconciliation parameters shared with `spec/conformance/syncplay.vectors.json`.
public struct DriftConfig: Sendable, Equatable, Codable {
    public let softThresholdMs: UInt64
    public let hardSeekThresholdMs: UInt64
    public let minRate: Double
    public let maxRate: Double

    public init(softThresholdMs: UInt64 = 40, hardSeekThresholdMs: UInt64 = 400, minRate: Double = 0.97, maxRate: Double = 1.03) {
        self.softThresholdMs = softThresholdMs
        self.hardSeekThresholdMs = hardSeekThresholdMs
        self.minRate = minRate
        self.maxRate = maxRate
    }

    public static let standard = DriftConfig()
}

public enum SyncplayEvent: Sendable, Equatable {
    case remoteState(nowMs: UInt64, fromDeviceID: String?, commandID: UInt64, paused: Bool, positionMs: UInt64)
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
}

/// Deterministic SyncPlay command arbiter and drift reconciler. The room command counter is
/// monotonic: stale and self-echoed commands are rejected without mutating playback.
public struct SyncplayMachine: Sendable, Equatable {
    public let localDeviceID: String
    public private(set) var commandID: UInt64
    public private(set) var paused: Bool
    public private(set) var positionMs: UInt64
    public private(set) var lastUpdateMs: UInt64
    public private(set) var playbackRate: Double = 1.0
    public private(set) var lastSenderDeviceID: String?
    public let drift: DriftConfig

    public init(
        localDeviceID: String,
        commandID: UInt64 = 0,
        paused: Bool = true,
        positionMs: UInt64 = 0,
        lastUpdateMs: UInt64,
        drift: DriftConfig = .standard
    ) {
        self.localDeviceID = localDeviceID
        self.commandID = commandID
        self.paused = paused
        self.positionMs = positionMs
        self.lastUpdateMs = lastUpdateMs
        self.drift = drift
    }

    /// Local playback head at `nowMs`, without mutating state.
    public func projectedPositionMs(at nowMs: UInt64) -> UInt64 {
        guard !paused else { return positionMs }
        let elapsed = nowMs >= lastUpdateMs ? nowMs - lastUpdateMs : 0
        return positionMs.addingReportingOverflow(elapsed).overflow ? .max : positionMs + elapsed
    }

    public mutating func apply(_ event: SyncplayEvent) -> SyncplayOutcome {
        switch event {
        case let .remoteState(nowMs, from, commandID, paused, positionMs):
            applyRemote(nowMs: nowMs, from: from, commandID: commandID, paused: paused, positionMs: positionMs)
        case let .localSeek(nowMs, positionMs):
            applyLocal(nowMs: nowMs, paused: paused, positionMs: positionMs)
        case let .localPause(nowMs, positionMs):
            applyLocal(nowMs: nowMs, paused: true, positionMs: positionMs)
        case let .localPlay(nowMs, positionMs):
            applyLocal(nowMs: nowMs, paused: false, positionMs: positionMs)
        }
    }

    private mutating func applyRemote(nowMs: UInt64, from: String?, commandID incoming: UInt64, paused remotePaused: Bool, positionMs remote: UInt64) -> SyncplayOutcome {
        if from == localDeviceID, incoming <= commandID { return rejected(.selfEcho) }
        if incoming <= commandID { return rejected(.staleCommand) }

        let projected = projectedPositionMs(at: nowMs)
        let driftMs: Int64 = remote >= projected
            ? Int64(clamping: remote - projected)
            : -Int64(clamping: projected - remote)
        let absDrift = driftMs.magnitude

        let action: SyncplayAction
        var nextRate = 1.0
        if paused != remotePaused {
            action = .hardSeek(targetPositionMs: remote, paused: remotePaused)
        } else if remotePaused {
            action = absDrift > 0 ? .hardSeek(targetPositionMs: remote, paused: true) : .none
        } else if absDrift > drift.hardSeekThresholdMs {
            action = .hardSeek(targetPositionMs: remote, paused: false)
        } else if absDrift > drift.softThresholdMs {
            nextRate = nudgeRate(driftMs: driftMs, absDrift: absDrift)
            action = .softNudge(playbackRate: nextRate, driftMs: driftMs)
        } else {
            action = .none
        }

        commandID = incoming
        paused = remotePaused
        positionMs = remote
        lastUpdateMs = nowMs
        playbackRate = nextRate
        lastSenderDeviceID = from
        return outcome(accepted: true, reject: nil, action: action)
    }

    private mutating func applyLocal(nowMs: UInt64, paused nextPaused: Bool, positionMs next: UInt64) -> SyncplayOutcome {
        commandID = commandID == .max ? .max : commandID + 1
        paused = nextPaused
        positionMs = next
        lastUpdateMs = nowMs
        playbackRate = 1.0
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
            action: action
        )
    }

    private func nudgeRate(driftMs: Int64, absDrift: UInt64) -> Double {
        let span = Double(max(drift.hardSeekThresholdMs, 1))
        let ratio = min(max(Double(absDrift) / span, 0), 1)
        let candidate = driftMs >= 0
            ? 1.0 + (drift.maxRate - 1.0) * ratio
            : 1.0 - (1.0 - drift.minRate) * ratio
        return min(max(candidate, drift.minRate), drift.maxRate)
    }
}
