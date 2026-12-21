import Foundation
import MultiplexCore
import TearHost

// MARK: - SyncplayArbiterHost (REAL MultiplexCore.SyncplayMachine + SyncPlayLivenessWatchdog)

enum SyncplayHostAction: Codable, Sendable, Equatable {
    case localPlay(deltaMs: Int, positionMs: Int)
    case localPause(deltaMs: Int, positionMs: Int)
    case localSeek(deltaMs: Int, positionMs: Int)
    case remoteState(
        deltaMs: Int,
        fromSelf: Bool,
        commandOffset: Int,
        paused: Bool,
        positionMs: Int,
        measuredOffset: Int
    )
    case remoteDrift(deltaMs: Int, driftMs: Int)
    case abandonClaim
    case blackholeReconnect(silentMs: Int, replayPaused: Bool, replayPositionMs: Int)
}

struct SyncplayHostReply: Codable, Sendable, Equatable {
    let accepted: Bool
    let rejectReason: String?
    let commandID: UInt64
    let confirmedCommandID: UInt64
    let paused: Bool
    let positionMs: UInt64
    let playbackRate: Double
    let actionTag: String
    let authority: String
    let pingSent: Bool
    let timedOut: Bool
    let rolledBackClaim: Bool
}

struct SyncplayHostSnap: Codable, Sendable, Equatable {
    let commandID: UInt64
    let confirmedCommandID: UInt64
    let paused: Bool
    let positionMs: UInt64
    let playbackRate: Double
    let authority: String
    let nowMs: UInt64
}

final class SyncplayArbiterHost: TearHostApp, @unchecked Sendable {
    typealias Action = SyncplayHostAction
    typealias Reply = SyncplayHostReply
    typealias Snap = SyncplayHostSnap

    static let localDeviceID = "apple-tv-main"
    static let peerDeviceID = "web-peer"

    private let lock = NSLock()
    private var machine: SyncplayMachine
    private var watchdog: SyncPlayLivenessWatchdog
    private var nowMs: UInt64 = 10_000
    private let bug: String?

    init(ctx: HostCtx) throws {
        self.bug = ctx.bug
        self.machine = SyncplayMachine(
            localDeviceID: Self.localDeviceID,
            commandID: 1,
            paused: true,
            positionMs: 30_000,
            lastUpdateMs: 10_000,
            authority: .confirmed,
            drift: .standard
        )
        self.watchdog = SyncPlayLivenessWatchdog(
            idlePingMs: SyncPlayLivenessWatchdog.defaultIdlePingMs,
            pongTimeoutMs: SyncPlayLivenessWatchdog.defaultPongTimeoutMs,
            startedAtMs: 10_000
        )
    }

    func act(_ action: SyncplayHostAction, ctx: HostCtx) throws -> SyncplayHostReply {
        lock.lock()
        defer { lock.unlock() }

        switch action {
        case let .localPlay(deltaMs, positionMs):
            nowMs += UInt64(max(0, deltaMs))
            let outcome = machine.apply(.localPlay(nowMs: nowMs, positionMs: UInt64(max(0, positionMs))))
            return Self.makeReply(outcome: outcome, machine: machine)

        case let .localPause(deltaMs, positionMs):
            nowMs += UInt64(max(0, deltaMs))
            let outcome = machine.apply(.localPause(nowMs: nowMs, positionMs: UInt64(max(0, positionMs))))
            return Self.makeReply(outcome: outcome, machine: machine)

        case let .localSeek(deltaMs, positionMs):
            nowMs += UInt64(max(0, deltaMs))
            let outcome = machine.apply(.localSeek(nowMs: nowMs, positionMs: UInt64(max(0, positionMs))))
            return Self.makeReply(outcome: outcome, machine: machine)

        case let .remoteState(deltaMs, fromSelf, commandOffset, paused, positionMs, measuredOffset):
            nowMs += UInt64(max(0, deltaMs))
            watchdog.recordInbound(nowMs: nowMs)
            let rawIncoming = Int64(machine.commandID) + Int64(commandOffset)
            let incoming = rawIncoming < 0 ? UInt64(0) : UInt64(rawIncoming)
            let remotePos = UInt64(max(0, positionMs))
            let projected = machine.projectedPositionMs(at: nowMs)
            let measured = UInt64(max(0, Int64(projected) + Int64(measuredOffset)))
            let sender = fromSelf ? Self.localDeviceID : Self.peerDeviceID

            // Planted bug `stale-accept`: re-instantiates machine with lower commandID so a stale
            // remote state is erroneously accepted and regresses commandID.
            if bug == "stale-accept", incoming < machine.commandID {
                var broken = SyncplayMachine(
                    localDeviceID: Self.localDeviceID,
                    commandID: incoming,
                    paused: machine.paused,
                    positionMs: machine.positionMs,
                    lastUpdateMs: machine.lastUpdateMs,
                    playbackRate: machine.playbackRate,
                    authority: machine.authority,
                    drift: machine.drift
                )
                let outcome = broken.apply(.remoteState(
                    nowMs: nowMs,
                    fromDeviceID: sender,
                    commandID: incoming,
                    paused: paused,
                    positionMs: remotePos,
                    localPositionMs: measured
                ))
                machine = broken
                return Self.makeReply(outcome: outcome, machine: machine)
            }

            let outcome = machine.apply(.remoteState(
                nowMs: nowMs,
                fromDeviceID: sender,
                commandID: incoming,
                paused: paused,
                positionMs: remotePos,
                localPositionMs: measured
            ))
            return Self.makeReply(outcome: outcome, machine: machine)

        case let .remoteDrift(deltaMs, driftMs):
            nowMs += UInt64(max(0, deltaMs))
            watchdog.recordInbound(nowMs: nowMs)
            let localPos = machine.projectedPositionMs(at: nowMs)
            let remotePos = UInt64(max(0, Int64(localPos) + Int64(driftMs)))
            let outcome = machine.apply(.remoteState(
                nowMs: nowMs,
                fromDeviceID: Self.peerDeviceID,
                commandID: machine.commandID + 1,
                paused: false,
                positionMs: remotePos,
                localPositionMs: localPos
            ))
            return Self.makeReply(outcome: outcome, machine: machine)

        case .abandonClaim:
            let rolledBack = machine.rollbackUnacknowledgedClaim()
            return SyncplayHostReply(
                accepted: true,
                rejectReason: nil,
                commandID: machine.commandID,
                confirmedCommandID: machine.lastConfirmed?.commandID ?? machine.commandID,
                paused: machine.paused,
                positionMs: machine.positionMs,
                playbackRate: machine.playbackRate,
                actionTag: "none",
                authority: machine.authority == .claimed ? "claimed" : "confirmed",
                pingSent: false,
                timedOut: false,
                rolledBackClaim: rolledBack
            )

        case let .blackholeReconnect(silentMs, replayPaused, replayPositionMs):
            let confirmedCmdID = machine.lastConfirmed?.commandID ?? machine.commandID

            // Stage 1: advance past idlePingMs -> watchdog emits `.sendPing`.
            if let pingDeadline = watchdog.nextDeadlineMs() {
                nowMs = max(nowMs, pingDeadline)
            }
            let pingAction = watchdog.poll(nowMs: nowMs)

            // Stage 2: advance past pongTimeoutMs with zero inbound -> watchdog emits `.timedOut`.
            if let timeoutDeadline = watchdog.nextDeadlineMs() {
                nowMs = max(nowMs, timeoutDeadline) + UInt64(max(0, silentMs))
            }
            let timeoutAction = watchdog.poll(nowMs: nowMs)

            // On timeout, close dead socket, roll back any unacknowledged local claim, then reconnect.
            let rolledBack = machine.rollbackUnacknowledgedClaim()
            watchdog.reset(nowMs: nowMs)
            watchdog.recordInbound(nowMs: nowMs)

            // Server replays the last confirmed room commandID on the freshly connected socket.
            let outcome = machine.apply(.remoteState(
                nowMs: nowMs,
                fromDeviceID: Self.peerDeviceID,
                commandID: confirmedCmdID,
                paused: replayPaused,
                positionMs: UInt64(max(0, replayPositionMs)),
                localPositionMs: nil
            ))
            return Self.makeReply(
                outcome: outcome,
                machine: machine,
                pingSent: pingAction == .sendPing,
                timedOut: timeoutAction == .timedOut,
                rolledBackClaim: rolledBack
            )
        }
    }

    func observe(ctx: HostCtx) -> SyncplayHostSnap? {
        lock.lock()
        defer { lock.unlock() }
        return SyncplayHostSnap(
            commandID: machine.commandID,
            confirmedCommandID: machine.lastConfirmed?.commandID ?? machine.commandID,
            paused: machine.paused,
            positionMs: machine.positionMs,
            playbackRate: machine.playbackRate,
            authority: machine.authority == .claimed ? "claimed" : "confirmed",
            nowMs: nowMs
        )
    }

    private static func makeReply(
        outcome: SyncplayOutcome,
        machine: SyncplayMachine,
        pingSent: Bool = false,
        timedOut: Bool = false,
        rolledBackClaim: Bool = false
    ) -> SyncplayHostReply {
        let reason: String? = switch outcome.rejectReason {
        case .staleCommand: "staleCommand"
        case .selfEcho: "selfEcho"
        case nil: nil
        }
        return SyncplayHostReply(
            accepted: outcome.accepted,
            rejectReason: reason,
            commandID: outcome.commandID,
            confirmedCommandID: machine.lastConfirmed?.commandID ?? outcome.commandID,
            paused: outcome.paused,
            positionMs: outcome.positionMs,
            playbackRate: outcome.playbackRate,
            actionTag: outcome.action.tag,
            authority: machine.authority == .claimed ? "claimed" : "confirmed",
            pingSent: pingSent,
            timedOut: timedOut,
            rolledBackClaim: rolledBackClaim
        )
    }
}

struct SyncplayOracleState: Sendable, Equatable, Encodable {
    var commandID: UInt64 = 1
    var confirmedCommandID: UInt64 = 1
    var confirmedPaused: Bool = true
    var confirmedPositionMs: UInt64 = 30_000
    var paused: Bool = true
    var positionMs: UInt64 = 30_000
    var authority: String = "confirmed"
    var lastActionTag: String = "none"
    var blackholeReconnectCount: Int = 0
    var blackholeRollbackCount: Int = 0
    var stepCount: Int = 0
}

struct SyncplayArbiterTest: TearTest {
    typealias State = SyncplayOracleState
    typealias Action = SyncplayHostAction

    static let plantedBug = "stale-accept"

    func info() -> TestInfo {
        TestInfo(
            id: "syncplay-arbiter",
            description: "REAL MultiplexCore.SyncplayMachine + SyncPlayLivenessWatchdog invariants (monotonic commandID, stale rejection, self-echo suppression, drift bounds, blackhole reconnect claim rollback)",
            maxSteps: 16,
            bug: Self.plantedBug,
            hosts: ["arbiter"]
        )
    }

    func hosts() -> [String: AnyTearHost] {
        ["arbiter": AnyTearHost(SyncplayArbiterHost.self)]
    }

    func state() -> SyncplayOracleState {
        SyncplayOracleState()
    }

    func choices(_ w: World<SyncplayOracleState>) -> [Choice<SyncplayHostAction>] {
        [
            .generated(
                name: "localPlay",
                gen: g.object([
                    "localPlay": g.object([
                        "deltaMs": g.int(0, 2_000),
                        "positionMs": g.int(0, 120_000),
                    ]),
                ]),
                weight: 2
            ),
            .generated(
                name: "localPause",
                gen: g.object([
                    "localPause": g.object([
                        "deltaMs": g.int(0, 2_000),
                        "positionMs": g.int(0, 120_000),
                    ]),
                ]),
                weight: 2
            ),
            .generated(
                name: "localSeek",
                gen: g.object([
                    "localSeek": g.object([
                        "deltaMs": g.int(0, 2_000),
                        "positionMs": g.int(0, 120_000),
                    ]),
                ]),
                weight: 2
            ),
            .generated(
                name: "remoteState",
                gen: g.object([
                    "remoteState": g.object([
                        "deltaMs": g.int(0, 1_500),
                        "fromSelf": g.bool(),
                        "commandOffset": g.int(-2, 2),
                        "paused": g.bool(),
                        "positionMs": g.int(0, 120_000),
                        "measuredOffset": g.int(-600, 600),
                    ]),
                ]),
                weight: 5
            ),
            .generated(
                name: "remoteDrift",
                gen: g.object([
                    "remoteDrift": g.object([
                        "deltaMs": g.int(0, 1_000),
                        "driftMs": g.int(-500, 500),
                    ]),
                ]),
                weight: 3
            ),
            .exact(.abandonClaim, weight: 1),
            .generated(
                name: "blackholeReconnect",
                gen: g.object([
                    "blackholeReconnect": g.object([
                        "silentMs": g.int(0, 5_000),
                        "replayPaused": g.bool(),
                        "replayPositionMs": g.int(0, 120_000),
                    ]),
                ]),
                weight: 3
            ),
        ]
    }

    func act(_ w: inout World<SyncplayOracleState>, _ action: SyncplayHostAction) throws {
        _ = w.send("arbiter", action)
    }

    func reply(_ w: inout World<SyncplayOracleState>, _ sent: Sent, _ replyJSON: TearHost.JSONValue) throws {
        let action = try sent.decode(SyncplayHostAction.self)
        let reply = try decodeJSON(replyJSON, as: SyncplayHostReply.self)
        let prev = w.state

        try TearHost.assert(
            reply.confirmedCommandID >= prev.confirmedCommandID,
            "monotonic-confirmed-command-id",
            "confirmedCommandID regressed from \(prev.confirmedCommandID) to \(reply.confirmedCommandID)"
        )

        switch action {
        case let .localPlay(_, positionMs):
            try TearHost.assert(
                reply.commandID >= prev.commandID,
                "monotonic-command-id",
                "commandID regressed from \(prev.commandID) to \(reply.commandID)"
            )
            try TearHost.assert(reply.accepted, "local-play-accepted")
            try expect(reply.commandID, "local-play-cmd-id").toEqual(prev.commandID + 1)
            try expect(reply.authority, "local-play-authority").toEqual("claimed")
            try expect(reply.actionTag, "local-play-action").toEqual("broadcast")
            try expect(reply.paused, "local-play-paused").toEqual(false)
            try expect(reply.positionMs, "local-play-pos").toEqual(UInt64(max(0, positionMs)))
            try expect(reply.playbackRate, "local-play-rate").toEqual(1.0)

        case let .localPause(_, positionMs):
            try TearHost.assert(
                reply.commandID >= prev.commandID,
                "monotonic-command-id",
                "commandID regressed from \(prev.commandID) to \(reply.commandID)"
            )
            try TearHost.assert(reply.accepted, "local-pause-accepted")
            try expect(reply.commandID, "local-pause-cmd-id").toEqual(prev.commandID + 1)
            try expect(reply.authority, "local-pause-authority").toEqual("claimed")
            try expect(reply.actionTag, "local-pause-action").toEqual("broadcast")
            try expect(reply.paused, "local-pause-paused").toEqual(true)
            try expect(reply.positionMs, "local-pause-pos").toEqual(UInt64(max(0, positionMs)))
            try expect(reply.playbackRate, "local-pause-rate").toEqual(1.0)

        case let .localSeek(_, positionMs):
            try TearHost.assert(
                reply.commandID >= prev.commandID,
                "monotonic-command-id",
                "commandID regressed from \(prev.commandID) to \(reply.commandID)"
            )
            try TearHost.assert(reply.accepted, "local-seek-accepted")
            try expect(reply.commandID, "local-seek-cmd-id").toEqual(prev.commandID + 1)
            try expect(reply.authority, "local-seek-authority").toEqual("claimed")
            try expect(reply.actionTag, "local-seek-action").toEqual("broadcast")
            try expect(reply.paused, "local-seek-paused").toEqual(prev.paused)
            try expect(reply.positionMs, "local-seek-pos").toEqual(UInt64(max(0, positionMs)))
            try expect(reply.playbackRate, "local-seek-rate").toEqual(1.0)

        case let .remoteState(_, fromSelf, commandOffset, paused, positionMs, _):
            try TearHost.assert(
                reply.commandID >= prev.commandID,
                "monotonic-command-id",
                "commandID regressed from \(prev.commandID) to \(reply.commandID)"
            )
            let rawIncoming = Int64(prev.commandID) + Int64(commandOffset)
            let incoming = rawIncoming < 0 ? UInt64(0) : UInt64(rawIncoming)
            if incoming < prev.commandID {
                try TearHost.assert(!reply.accepted, "stale-rejected", "stale remote command \(incoming) < \(prev.commandID) was accepted")
                try expect(reply.rejectReason, "stale-reason").toEqual("staleCommand")
                try expect(reply.commandID, "stale-preserves-cmd-id").toEqual(prev.commandID)
                try expect(reply.actionTag, "stale-no-action").toEqual("none")
            } else if incoming == prev.commandID, prev.authority == "claimed", fromSelf {
                try TearHost.assert(!reply.accepted, "self-echo-suppressed")
                try expect(reply.rejectReason, "self-echo-reason").toEqual("selfEcho")
                try expect(reply.authority, "self-echo-confirms").toEqual("confirmed")
                try expect(reply.actionTag, "self-echo-no-action").toEqual("none")
                w.state.confirmedCommandID = reply.commandID
                w.state.confirmedPaused = reply.paused
                w.state.confirmedPositionMs = reply.positionMs
            } else {
                try TearHost.assert(reply.accepted, "remote-accepted")
                try expect(reply.commandID, "remote-cmd-id").toEqual(incoming)
                try expect(reply.authority, "remote-confirms").toEqual("confirmed")
                try expect(reply.paused, "remote-paused").toEqual(paused)
                try expect(reply.positionMs, "remote-pos").toEqual(UInt64(max(0, positionMs)))
                if reply.actionTag == "soft_nudge" {
                    let drift = DriftConfig.standard
                    try TearHost.assert(!paused, "no-soft-nudge-while-paused")
                    try TearHost.assert(
                        reply.playbackRate >= drift.minRate && reply.playbackRate <= drift.maxRate,
                        "soft-nudge-rate-bounds",
                        "rate \(reply.playbackRate) outside [\(drift.minRate), \(drift.maxRate)]"
                    )
                } else {
                    try expect(reply.playbackRate, "non-nudge-rate").toEqual(1.0)
                }
                w.state.confirmedCommandID = reply.commandID
                w.state.confirmedPaused = reply.paused
                w.state.confirmedPositionMs = reply.positionMs
            }

        case .remoteDrift:
            try TearHost.assert(
                reply.commandID >= prev.commandID,
                "monotonic-command-id",
                "commandID regressed from \(prev.commandID) to \(reply.commandID)"
            )
            try TearHost.assert(reply.accepted, "remote-drift-accepted")
            try expect(reply.commandID, "remote-drift-cmd-id").toEqual(prev.commandID + 1)
            try expect(reply.authority, "remote-drift-confirms").toEqual("confirmed")
            try expect(reply.paused, "remote-drift-playing").toEqual(false)
            if reply.actionTag == "soft_nudge" {
                let drift = DriftConfig.standard
                try TearHost.assert(
                    reply.playbackRate >= drift.minRate && reply.playbackRate <= drift.maxRate,
                    "soft-nudge-rate-bounds",
                    "rate \(reply.playbackRate) outside [\(drift.minRate), \(drift.maxRate)]"
                )
            } else {
                try expect(reply.playbackRate, "non-nudge-rate").toEqual(1.0)
            }
            w.state.confirmedCommandID = reply.commandID
            w.state.confirmedPaused = reply.paused
            w.state.confirmedPositionMs = reply.positionMs

        case .abandonClaim:
            try expect(reply.authority, "abandon-confirms").toEqual("confirmed")
            try expect(reply.rolledBackClaim, "abandon-rollback-flag").toEqual(prev.authority == "claimed")
            try expect(reply.commandID, "abandon-restores-confirmed-cmd-id").toEqual(prev.confirmedCommandID)
            try expect(reply.paused, "abandon-restores-confirmed-paused").toEqual(prev.confirmedPaused)
            try expect(reply.positionMs, "abandon-restores-confirmed-pos").toEqual(prev.confirmedPositionMs)

        case let .blackholeReconnect(_, replayPaused, replayPositionMs):
            try TearHost.assert(reply.pingSent, "blackhole-emits-ping-before-timeout")
            try TearHost.assert(reply.timedOut, "blackhole-triggers-timeout")
            try expect(reply.rolledBackClaim, "blackhole-rolls-back-unacked-claim").toEqual(prev.authority == "claimed")
            try TearHost.assert(
                reply.accepted,
                "blackhole-reconnect-accepts-replayed-state",
                "replayed room state at commandID \(prev.confirmedCommandID) was rejected after blackhole"
            )
            try expect(reply.commandID, "blackhole-reconnect-cmd-id").toEqual(prev.confirmedCommandID)
            try expect(reply.authority, "blackhole-reconnect-confirms").toEqual("confirmed")
            try expect(reply.paused, "blackhole-reconnect-paused").toEqual(replayPaused)
            try expect(reply.positionMs, "blackhole-reconnect-pos").toEqual(UInt64(max(0, replayPositionMs)))
            w.state.confirmedCommandID = reply.commandID
            w.state.confirmedPaused = reply.paused
            w.state.confirmedPositionMs = reply.positionMs
            w.state.blackholeReconnectCount += 1
            if reply.rolledBackClaim {
                w.state.blackholeRollbackCount += 1
            }
        }

        w.state.commandID = reply.commandID
        w.state.paused = reply.paused
        w.state.positionMs = reply.positionMs
        w.state.authority = reply.authority
        w.state.lastActionTag = reply.actionTag
        w.state.stepCount += 1
    }

    func check(_ w: World<SyncplayOracleState>) throws {
        guard let snapJSON = w.snapshot("arbiter") else {
            throw TestFailure.assert("snapshot-present", "missing arbiter snapshot")
        }
        let snap = try decodeJSON(snapJSON, as: SyncplayHostSnap.self)
        try expect(snap.commandID, "snap-command-id").toEqual(w.state.commandID)
        try expect(snap.confirmedCommandID, "snap-confirmed-command-id").toEqual(w.state.confirmedCommandID)
        try expect(snap.paused, "snap-paused").toEqual(w.state.paused)
        try expect(snap.positionMs, "snap-position").toEqual(w.state.positionMs)
        try expect(snap.authority, "snap-authority").toEqual(w.state.authority)
        w.collect("action:\(w.state.lastActionTag)")
        if w.state.blackholeReconnectCount > 0 {
            w.collect("blackhole-reconnect")
        }
        if w.state.blackholeRollbackCount > 0 {
            w.collect("blackhole-reconnect:claim-rollback")
        }
    }
}
