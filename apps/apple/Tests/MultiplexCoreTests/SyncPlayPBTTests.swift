import Foundation
import TearPBT
import TearPBTSwiftTesting
import Testing
@testable import MultiplexCore

// MARK: - Generators

private enum ArbiterStep: Sendable {
    case localPlay(deltaMs: UInt64, positionMs: UInt64)
    case localPause(deltaMs: UInt64, positionMs: UInt64)
    case localSeek(deltaMs: UInt64, positionMs: UInt64)
    case remote(
        deltaMs: UInt64,
        fromSelf: Bool,
        peerName: String?,
        commandOffset: Int,
        paused: Bool,
        positionMs: UInt64,
        localPositionMs: UInt64?
    )
    case abandonClaim
}

private struct ArbiterTraceInput: Sendable {
    let initialCommandID: UInt64
    let initialPaused: Bool
    let initialPositionMs: UInt64
    let initialNowMs: UInt64
    let initialClaimed: Bool
    let steps: [ArbiterStep]

    static let gen: Gen<ArbiterTraceInput> = Gen.record { d in
        let stepGen: Gen<ArbiterStep> = Gen.frequency([
            (
                weight: 2,
                gen: Gen.record { s in
                    ArbiterStep.localPlay(
                        deltaMs: try s.draw(.uint64(in: 0...5_000)),
                        positionMs: try s.draw(.uint64(in: 0...600_000))
                    )
                }
            ),
            (
                weight: 2,
                gen: Gen.record { s in
                    ArbiterStep.localPause(
                        deltaMs: try s.draw(.uint64(in: 0...5_000)),
                        positionMs: try s.draw(.uint64(in: 0...600_000))
                    )
                }
            ),
            (
                weight: 2,
                gen: Gen.record { s in
                    ArbiterStep.localSeek(
                        deltaMs: try s.draw(.uint64(in: 0...5_000)),
                        positionMs: try s.draw(.uint64(in: 0...600_000))
                    )
                }
            ),
            (
                weight: 6,
                gen: Gen.record { s in
                    ArbiterStep.remote(
                        deltaMs: try s.draw(.uint64(in: 0...5_000)),
                        fromSelf: try s.draw(.bool(p: 0.35)),
                        peerName: try s.draw(.option(.constantFrom("peer-b", "peer-c", "server"))),
                        commandOffset: try s.draw(.int(in: -3...3)),
                        paused: try s.draw(.bool()),
                        positionMs: try s.draw(.uint64(in: 0...600_000)),
                        localPositionMs: try s.draw(.option(.uint64(in: 0...600_000)))
                    )
                }
            ),
            (weight: 1, gen: Gen.constant(ArbiterStep.abandonClaim)),
        ])

        return ArbiterTraceInput(
            initialCommandID: try d.draw(.uint64(in: 0...50)),
            initialPaused: try d.draw(.bool()),
            initialPositionMs: try d.draw(.uint64(in: 0...600_000)),
            initialNowMs: try d.draw(.uint64(in: 1_000...100_000)),
            initialClaimed: try d.draw(.bool(p: 0.3)),
            steps: try d.draw(.array(stepGen, minLength: 1, maxLength: 24))
        )
    }
}

private struct DriftCaseInput: Sendable {
    let softThresholdMs: UInt64
    let hardSeekThresholdMs: UInt64
    let maxRateDeltaBps: Int // 100...500 => 1.01...1.05, symmetric around 1.0
    let pausedSeekThresholdMs: UInt64
    let localPositionMs: UInt64
    let driftDeltaMs: Int64
    let initialPaused: Bool
    let remotePaused: Bool

    var config: DriftConfig {
        let delta = Double(maxRateDeltaBps) / 10_000.0
        return DriftConfig(
            softThresholdMs: softThresholdMs,
            hardSeekThresholdMs: hardSeekThresholdMs,
            minRate: 1.0 - delta,
            maxRate: 1.0 + delta,
            pausedSeekThresholdMs: pausedSeekThresholdMs
        )
    }

    static let gen: Gen<DriftCaseInput> = Gen.record { d in
        let soft = try d.draw(.uint64(in: 10...150))
        let hardGap = try d.draw(.uint64(in: 50...1_000))
        let hard = soft + hardGap
        let localPos = try d.draw(.uint64(in: 5_000...500_000))
        // Biased across deadzone, soft-nudge zone, and hard-seek zone.
        let driftDelta: Int64 = try d.draw(Gen.frequency([
            (weight: 2, gen: Gen.int(in: -Int(soft)...Int(soft)).map(Int64.init)),
            (weight: 4, gen: Gen.int(in: Int(soft + 1)...Int(hard)).map(Int64.init)),
            (weight: 4, gen: Gen.int(in: Int(soft + 1)...Int(hard)).map { -Int64($0) }),
            (weight: 3, gen: Gen.int(in: Int(hard + 1)...Int(hard + 2_000)).map(Int64.init)),
            (weight: 3, gen: Gen.int(in: Int(hard + 1)...Int(hard + 2_000)).map { -Int64($0) }),
        ]))
        return DriftCaseInput(
            softThresholdMs: soft,
            hardSeekThresholdMs: hard,
            maxRateDeltaBps: try d.draw(.int(in: 100...500)),
            pausedSeekThresholdMs: try d.draw(.uint64(in: 0...50)),
            localPositionMs: localPos,
            driftDeltaMs: driftDelta,
            initialPaused: try d.draw(.bool(p: 0.2)),
            remotePaused: try d.draw(.bool(p: 0.2))
        )
    }
}

private enum OutboundFrameCase: Sendable {
    case hello(username: String, room: String)
    case state(commandID: UInt64, paused: Bool, positionMs: UInt64, doSeek: Bool, nowMs: UInt64)
    case serverAck(server: UInt64, paused: Bool, positionMs: UInt64, ping: [String: JSONValue]?, nowMs: UInt64)
    case ping(JSONValue)
    case pong(JSONValue)
    case list
    case chat(id: String, body: String, nowMs: UInt64)
    case reaction(id: String, emoji: String, nowMs: UInt64)

    static let scalarJSON: Gen<JSONValue> = Gen.oneOf([
        Gen.constant(JSONValue.null),
        Gen.bool().map(JSONValue.bool),
        Gen.int64(in: -1_000_000...1_000_000).map(JSONValue.integer),
        Gen.string(minLength: 0, maxLength: 24, charset: .asciiPrintable).map(JSONValue.string),
    ])

    static let jsonValueGen: Gen<JSONValue> = Gen.recursive(maxDepth: 3, base: scalarJSON) { inner in
        Gen.oneOf([
            Gen.array(inner, minLength: 0, maxLength: 4).map(JSONValue.array),
            Gen.dictionary(
                keys: Gen.string(minLength: 1, maxLength: 8, charset: .alphanumeric),
                values: inner,
                minLength: 0,
                maxLength: 4
            ).map(JSONValue.object),
        ])
    }

    static let gen: Gen<OutboundFrameCase> = Gen.oneOf([
        Gen.record { d in
            .hello(
                username: try d.draw(.string(minLength: 1, maxLength: 24, charset: .asciiPrintable)),
                room: try d.draw(.string(minLength: 1, maxLength: 24, charset: .asciiPrintable))
            )
        },
        Gen.record { d in
            .state(
                commandID: try d.draw(.uint64(in: 0...1_000_000)),
                paused: try d.draw(.bool()),
                positionMs: try d.draw(.uint64(in: 0...86_400_000)),
                doSeek: try d.draw(.bool()),
                nowMs: try d.draw(.uint64(in: 0...86_400_000))
            )
        },
        Gen.record { d in
            let pingKeys = Gen.string(minLength: 1, maxLength: 10, charset: .alphanumeric)
                .filter { $0 != "clientLatencyCalculation" }
            let ping = try d.draw(.option(.dictionary(keys: pingKeys, values: scalarJSON, minLength: 0, maxLength: 3)))
            return .serverAck(
                server: try d.draw(.uint64(in: 0...100_000)),
                paused: try d.draw(.bool()),
                positionMs: try d.draw(.uint64(in: 0...86_400_000)),
                ping: ping,
                nowMs: try d.draw(.uint64(in: 0...86_400_000))
            )
        },
        jsonValueGen.map(OutboundFrameCase.ping),
        jsonValueGen.map(OutboundFrameCase.pong),
        Gen.constant(OutboundFrameCase.list),
        Gen.record { d in
            .chat(
                id: try d.draw(.string(minLength: 1, maxLength: 20, charset: .alphanumeric)),
                body: try d.draw(.string(minLength: 0, maxLength: 64, charset: .unicode)),
                nowMs: try d.draw(.uint64(in: 0...9_999_999_999))
            )
        },
        Gen.record { d in
            .reaction(
                id: try d.draw(.string(minLength: 1, maxLength: 20, charset: .alphanumeric)),
                emoji: try d.draw(.constantFrom("🔥", "🍿", "❤️", "😂", "👏", "🎉")),
                nowMs: try d.draw(.uint64(in: 0...9_999_999_999))
            )
        },
    ])
}

private struct LeaderInput: Sendable {
    let candidates: [LeaderCandidate]
    let shuffleKeys: [Int]
    let elapsedMs: UInt64
    let staggerMs: UInt64

    static let gen: Gen<LeaderInput> = Gen.record { d in
        let count = try d.draw(.int(in: 0...12))
        let deviceIDs = try d.draw(
            Gen.uniqueArray(
                Gen.string(minLength: 1, maxLength: 12, charset: .asciiPrintable),
                minLength: count,
                maxLength: count
            )
        )
        var candidates: [LeaderCandidate] = []
        var shuffleKeys: [Int] = []
        candidates.reserveCapacity(count)
        shuffleKeys.reserveCapacity(count)
        for deviceID in deviceIDs {
            candidates.append(LeaderCandidate(
                plexUserID: try d.draw(.uint64(in: 1...8)),
                deviceID: deviceID,
                canCreateRoom: try d.draw(.bool(p: 0.6)),
                isPresent: try d.draw(.bool(p: 0.75))
            ))
            shuffleKeys.append(try d.draw(.int(in: 0...10_000)))
        }
        return LeaderInput(
            candidates: candidates,
            shuffleKeys: shuffleKeys,
            elapsedMs: try d.draw(.uint64(in: 0...100_000)),
            staggerMs: try d.draw(.uint64(in: 100...10_000))
        )
    }
}

private struct AudioMatchInput: Sendable {
    let plexStreams: [MediaStream]
    let nativeTracks: [MediaTrackDescriptor]

    static let gen: Gen<AudioMatchInput> = Gen.record { d in
        let langPairs: [(String?, String?)] = [
            ("English", "eng"),
            ("English", "en"),
            ("Spanish", "spa"),
            ("Spanish", "es"),
            ("Japanese", "jpn"),
            ("French", "fre"),
            ("Chinese", "zh-Hans"),
            ("Chinese", "zh-Hant"),
            (nil, nil),
        ]
        let codecs: [String?] = ["aac", "ac3", "eac3", "dca", "truehd", "flac", "opus", nil]
        let channels: [Int?] = [1, 2, 6, 8, nil]
        let titles: [String?] = [nil, "English", "Commentary", "Director's Commentary", "Audio Description", "5.1 Surround", "Stereo"]

        let plexCount = try d.draw(.int(in: 1...7))
        var plexStreams: [MediaStream] = []
        plexStreams.reserveCapacity(plexCount)
        for i in 0..<plexCount {
            let langIdx = try d.draw(.int(in: 0...(langPairs.count - 1)))
            let (language, langCode) = langPairs[langIdx]
            let title = try d.draw(.constantFrom(titles))
            let codec = try d.draw(.constantFrom(codecs))
            let ch = try d.draw(.constantFrom(channels))
            let sdh = try d.draw(.bool(p: 0.15))
            plexStreams.append(MediaStream(
                id: 100 + i,
                streamType: 2,
                index: i,
                codec: codec,
                language: language,
                languageCode: langCode,
                displayTitle: title,
                title: title,
                channels: ch,
                hearingImpaired: sdh
            ))
        }

        let useFallbackTrack = try d.draw(.bool(p: 0.15))
        var nativeTracks: [MediaTrackDescriptor] = []
        if useFallbackTrack {
            let rawIdx = try d.draw(.int(in: 0...max(plexCount, 1)))
            let langIdx = try d.draw(.int(in: 0...(langPairs.count - 1)))
            let (language, langCode) = langPairs[langIdx]
            nativeTracks.append(MediaTrackDescriptor(
                id: "av-audio-track-\(rawIdx)",
                index: rawIdx,
                displayName: language ?? "Audio \(rawIdx + 1)",
                rawDisplayName: language ?? "Audio \(rawIdx + 1)",
                languageCode: langCode,
                isForced: false,
                isSDH: false
            ))
        } else {
            let nativeCount = try d.draw(.int(in: 0...7))
            nativeTracks.reserveCapacity(nativeCount)
            for i in 0..<nativeCount {
                let langIdx = try d.draw(.int(in: 0...(langPairs.count - 1)))
                let (language, langCode) = langPairs[langIdx]
                let rawName = try d.draw(.constantFrom([
                    language ?? "Track \(i)",
                    "Commentary",
                    "Audio Description",
                    "\(language ?? "Audio") 5.1",
                    "\(language ?? "Audio") Stereo",
                    "Simplified Chinese",
                    "Traditional Chinese",
                ]))
                nativeTracks.append(MediaTrackDescriptor(
                    id: "native-audio-\(i)",
                    index: i,
                    displayName: rawName,
                    rawDisplayName: rawName,
                    languageCode: langCode,
                    isForced: false,
                    isSDH: try d.draw(.bool(p: 0.15))
                ))
            }
        }

        return AudioMatchInput(plexStreams: plexStreams, nativeTracks: nativeTracks)
    }
}

private enum WatchdogStep: Sendable {
    case tick(deltaMs: UInt64)
    case inbound(deltaMs: UInt64)
    case blackhole(idleExtraMs: UInt64, pongExtraMs: UInt64)
}

private struct WatchdogScheduleInput: Sendable {
    let idlePingMs: UInt64
    let pongTimeoutMs: UInt64
    let startedAtMs: UInt64
    let timelySteps: [WatchdogStep]
    let mixedSteps: [WatchdogStep]
    let blackholeIdleExtraMs: UInt64
    let blackholePongExtraMs: UInt64

    static let gen: Gen<WatchdogScheduleInput> = Gen.record { d in
        let idlePingMs = try d.draw(.uint64(in: 50...30_000))
        let pongTimeoutMs = try d.draw(.uint64(in: 20...15_000))
        let startedAtMs = try d.draw(.uint64(in: 0...100_000))

        let timelyStepGen: Gen<WatchdogStep> = Gen.frequency([
            (weight: 5, gen: Gen.uint64(in: 0...max(1, idlePingMs / 2)).map(WatchdogStep.tick)),
            (weight: 3, gen: Gen.uint64(in: 0...max(1, idlePingMs / 3)).map(WatchdogStep.inbound)),
        ])

        let mixedStepGen: Gen<WatchdogStep> = Gen.frequency([
            (weight: 4, gen: Gen.uint64(in: 0...(idlePingMs + pongTimeoutMs + 5_000)).map(WatchdogStep.tick)),
            (weight: 4, gen: Gen.uint64(in: 0...(idlePingMs + pongTimeoutMs)).map(WatchdogStep.inbound)),
            (
                weight: 1,
                gen: Gen.record { s in
                    WatchdogStep.blackhole(
                        idleExtraMs: try s.draw(.uint64(in: 0...10_000)),
                        pongExtraMs: try s.draw(.uint64(in: 0...10_000))
                    )
                }
            ),
        ])

        return WatchdogScheduleInput(
            idlePingMs: idlePingMs,
            pongTimeoutMs: pongTimeoutMs,
            startedAtMs: startedAtMs,
            timelySteps: try d.draw(.array(timelyStepGen, minLength: 2, maxLength: 32)),
            mixedSteps: try d.draw(.array(mixedStepGen, minLength: 1, maxLength: 32)),
            blackholeIdleExtraMs: try d.draw(.uint64(in: 0...20_000)),
            blackholePongExtraMs: try d.draw(.uint64(in: 0...20_000))
        )
    }
}

// MARK: - Properties

@Suite("MultiplexCore TearPBT properties")
struct SyncPlayPBTTests {
    @Test(.tearProperty())
    func arbiterCommandIdMonotonicitySelfEchoAndStaleRejection() throws {
        try checkProperty(ArbiterTraceInput.gen) { cx, input in
            let localDevice = "dev-local"
            var machine = SyncplayMachine(
                localDeviceID: localDevice,
                commandID: input.initialCommandID,
                paused: input.initialPaused,
                positionMs: input.initialPositionMs,
                lastUpdateMs: input.initialNowMs,
                authority: input.initialClaimed ? .claimed : .confirmed
            )
            var nowMs = input.initialNowMs

            for step in input.steps {
                let before = machine
                switch step {
                case .abandonClaim:
                    machine.abandonClaim()
                    try cx.assert(machine.authority == .confirmed, "abandonClaim must confirm authority")
                    if before.authority == .claimed, let confirmed = before.lastConfirmed {
                        try cx.assert(machine.commandID == confirmed.commandID, "abandonClaim must roll back commandID to last confirmed")
                        try cx.assert(machine.paused == confirmed.paused, "abandonClaim must roll back paused to last confirmed")
                        try cx.assert(machine.positionMs == confirmed.positionMs, "abandonClaim must roll back positionMs to last confirmed")
                        try cx.assert(machine.lastUpdateMs == confirmed.lastUpdateMs, "abandonClaim must roll back lastUpdateMs to last confirmed")
                        cx.collect("abandon_claim_rollback")
                    } else {
                        try cx.assert(machine.commandID == before.commandID, "abandonClaim without prior confirmed state must preserve commandID")
                        cx.collect("abandon_claim_noop")
                    }

                case let .localPlay(deltaMs, pos):
                    nowMs += deltaMs
                    let outcome = machine.apply(.localPlay(nowMs: nowMs, positionMs: pos))
                    try cx.assert(outcome.accepted, "localPlay must be accepted")
                    try cx.assert(outcome.rejectReason == nil)
                    try cx.assert(machine.commandID == before.commandID + 1, "localPlay must increment commandID")
                    try cx.assert(machine.authority == .claimed, "localPlay must claim authority")
                    try cx.assert(!machine.paused && machine.positionMs == pos && machine.playbackRate == 1.0)
                    try cx.assert(outcome.action == .broadcast(commandID: machine.commandID, paused: false, positionMs: pos))
                    cx.collect("local_play")

                case let .localPause(deltaMs, pos):
                    nowMs += deltaMs
                    let outcome = machine.apply(.localPause(nowMs: nowMs, positionMs: pos))
                    try cx.assert(outcome.accepted, "localPause must be accepted")
                    try cx.assert(outcome.rejectReason == nil)
                    try cx.assert(machine.commandID == before.commandID + 1, "localPause must increment commandID")
                    try cx.assert(machine.authority == .claimed, "localPause must claim authority")
                    try cx.assert(machine.paused && machine.positionMs == pos && machine.playbackRate == 1.0)
                    try cx.assert(outcome.action == .broadcast(commandID: machine.commandID, paused: true, positionMs: pos))
                    cx.collect("local_pause")

                case let .localSeek(deltaMs, pos):
                    nowMs += deltaMs
                    let outcome = machine.apply(.localSeek(nowMs: nowMs, positionMs: pos))
                    try cx.assert(outcome.accepted, "localSeek must be accepted")
                    try cx.assert(outcome.rejectReason == nil)
                    try cx.assert(machine.commandID == before.commandID + 1, "localSeek must increment commandID")
                    try cx.assert(machine.authority == .claimed, "localSeek must claim authority")
                    try cx.assert(machine.paused == before.paused && machine.positionMs == pos && machine.playbackRate == 1.0)
                    try cx.assert(outcome.action == .broadcast(commandID: machine.commandID, paused: before.paused, positionMs: pos))
                    cx.collect("local_seek")

                case let .remote(deltaMs, fromSelf, peerName, commandOffset, paused, pos, localPos):
                    nowMs += deltaMs
                    let rawIncoming = Int64(before.commandID) + Int64(commandOffset)
                    let incoming = rawIncoming < 0 ? UInt64(0) : UInt64(rawIncoming)
                    let sender: String? = fromSelf ? localDevice : peerName
                    let outcome = machine.apply(.remoteState(
                        nowMs: nowMs,
                        fromDeviceID: sender,
                        commandID: incoming,
                        paused: paused,
                        positionMs: pos,
                        localPositionMs: localPos
                    ))

                    // Monotonicity invariant: commandID NEVER decreases.
                    try cx.assert(
                        machine.commandID >= before.commandID,
                        "commandID regressed from \(before.commandID) to \(machine.commandID)"
                    )

                    if incoming < before.commandID {
                        cx.collect("remote_stale")
                        try cx.assert(!outcome.accepted, "stale command must be rejected")
                        try cx.assert(outcome.rejectReason == .staleCommand, "expected staleCommand rejectReason")
                        try cx.assert(outcome.action == .none, "stale command must produce .none action")
                        try cx.assert(machine == before, "stale command must not mutate machine state")
                    } else if incoming == before.commandID, before.authority == .claimed, sender == localDevice {
                        cx.collect("remote_self_echo")
                        try cx.assert(!outcome.accepted, "self-echo must be suppressed")
                        try cx.assert(outcome.rejectReason == .selfEcho, "expected selfEcho rejectReason")
                        try cx.assert(outcome.action == .none, "self-echo must not seek or nudge")
                        try cx.assert(machine.authority == .confirmed, "self-echo must confirm authority")
                        try cx.assert(machine.commandID == before.commandID)
                        try cx.assert(machine.paused == before.paused)
                        try cx.assert(machine.positionMs == before.positionMs)
                    } else {
                        cx.collect("remote_accepted_\(outcome.action.tag)")
                        try cx.assert(outcome.accepted, "valid remote state must be accepted")
                        try cx.assert(outcome.rejectReason == nil)
                        try cx.assert(machine.commandID == incoming)
                        try cx.assert(machine.authority == .confirmed)
                        try cx.assert(machine.paused == paused)
                        try cx.assert(machine.positionMs == pos)
                        try cx.assert(machine.playbackRate == outcome.playbackRate)
                        if case let .softNudge(rate, driftMs) = outcome.action {
                            try cx.assert(rate >= machine.drift.minRate && rate <= machine.drift.maxRate, "rate out of bounds: \(rate)")
                            try cx.assert(!paused, "softNudge must never occur while paused")
                            if driftMs > 0 {
                                try cx.assert(rate > 1.0, "positive drift must speed up, got \(rate)")
                            } else if driftMs < 0 {
                                try cx.assert(rate < 1.0, "negative drift must slow down, got \(rate)")
                            }
                        } else {
                            try cx.assert(machine.playbackRate == 1.0, "non-nudge must reset playbackRate to 1.0")
                        }
                    }
                }
            }
        }
    }

    @Test(.tearProperty())
    func arbiterDriftThresholdsSoftNudgeBoundsAndHardSeek() throws {
        try checkProperty(DriftCaseInput.gen) { cx, input in
            let config = input.config
            let remotePos = UInt64(max(0, Int64(input.localPositionMs) + input.driftDeltaMs))
            let actualDrift: Int64 = remotePos >= input.localPositionMs
                ? Int64(clamping: remotePos - input.localPositionMs)
                : -Int64(clamping: input.localPositionMs - remotePos)
            let absDrift = actualDrift.magnitude

            var machine = SyncplayMachine(
                localDeviceID: "dev-a",
                commandID: 5,
                paused: input.initialPaused,
                positionMs: input.localPositionMs,
                lastUpdateMs: 10_000,
                authority: .confirmed,
                drift: config
            )

            let outcome = machine.apply(.remoteState(
                nowMs: 10_000,
                fromDeviceID: "dev-b",
                commandID: 6,
                paused: input.remotePaused,
                positionMs: remotePos,
                localPositionMs: input.localPositionMs
            ))
            try cx.assert(outcome.accepted)

            if input.initialPaused != input.remotePaused {
                cx.collect("pause_transition_hard_seek")
                try cx.assert(outcome.action == .hardSeek(targetPositionMs: remotePos, paused: input.remotePaused))
                try cx.assert(outcome.playbackRate == 1.0)
            } else if input.remotePaused {
                if absDrift > config.pausedSeekThresholdMs {
                    cx.collect("paused_hard_seek")
                    try cx.assert(outcome.action == .hardSeek(targetPositionMs: remotePos, paused: true))
                } else {
                    cx.collect("paused_none")
                    try cx.assert(outcome.action == .none)
                }
                try cx.assert(outcome.playbackRate == 1.0)
            } else if absDrift > config.hardSeekThresholdMs {
                cx.collect("playing_hard_seek")
                try cx.assert(outcome.action == .hardSeek(targetPositionMs: remotePos, paused: false))
                try cx.assert(outcome.playbackRate == 1.0)
            } else if absDrift <= config.softThresholdMs {
                cx.collect("playing_deadzone")
                try cx.assert(outcome.action == .none)
                try cx.assert(outcome.playbackRate == 1.0)
            } else {
                cx.collect(actualDrift > 0 ? "soft_nudge_faster" : "soft_nudge_slower")
                guard case let .softNudge(rate, driftMs) = outcome.action else {
                    try cx.fail("expected softNudge for drift=\(actualDrift), got \(outcome.action)")
                }
                try cx.assert(driftMs == actualDrift)
                try cx.assert(rate >= config.minRate && rate <= config.maxRate, "rate \(rate) outside [\(config.minRate), \(config.maxRate)]")
                if actualDrift > 0 {
                    try cx.assert(rate > 1.0, "positive drift \(actualDrift) must yield rate > 1.0, got \(rate)")
                } else {
                    try cx.assert(rate < 1.0, "negative drift \(actualDrift) must yield rate < 1.0, got \(rate)")
                }
                let hold = config.nudgeHoldMs(rate: rate, driftMs: driftMs)
                try cx.assert(hold <= config.maxNudgeMs, "nudge hold \(hold) exceeded maxNudgeMs \(config.maxNudgeMs)")
            }
        }
    }

    @Test(.tearProperty())
    func syncPlayFramesEncodeDecodeRoundTrip() throws {
        try checkProperty(OutboundFrameCase.gen) { cx, frameCase in
            switch frameCase {
            case let .hello(username, room):
                cx.collect("hello")
                let wire = try SyncPlayFrames.hello(username: username, room: room)
                let decoded = try SyncPlayFrames.decode(wire)
                try cx.assert(decoded == .hello(.init(version: SyncPlayFrames.protocolVersion, username: username, room: .init(name: room))))

            case let .state(commandID, paused, positionMs, doSeek, nowMs):
                cx.collect("state")
                let wire = try SyncPlayFrames.state(
                    commandID: commandID,
                    paused: paused,
                    positionMs: positionMs,
                    doSeek: doSeek,
                    nowMs: nowMs
                )
                let decoded = try SyncPlayFrames.decode(wire)
                guard case let .state(state) = decoded else {
                    try cx.fail("expected .state, got \(decoded)")
                }
                try cx.assert(state.commandId == commandID)
                try cx.assert(state.playstate.paused == paused)
                try cx.assert(state.positionMs == positionMs, "positionMs round-trip drift: expected \(positionMs), got \(state.positionMs)")
                try cx.assert(state.playstate.doSeek == doSeek)
                try cx.assert(state.clientAck == commandID)
                try cx.assert(state.serverAck == 0)

            case let .serverAck(server, paused, positionMs, ping, nowMs):
                cx.collect("server_ack")
                let wire = try SyncPlayFrames.serverAck(
                    server,
                    paused: paused,
                    positionMs: positionMs,
                    ping: ping,
                    nowMs: nowMs
                )
                let decoded = try SyncPlayFrames.decode(wire)
                guard case let .state(state) = decoded else {
                    try cx.fail("expected .state for serverAck, got \(decoded)")
                }
                try cx.assert(state.commandId == nil)
                try cx.assert(state.serverAck == server)
                try cx.assert(state.clientAck == 0)
                try cx.assert(state.playstate.paused == paused)
                try cx.assert(state.positionMs == positionMs)
                try cx.assert(state.playstate.doSeek == false)
                try cx.assert(state.ping?["clientLatencyCalculation"] != nil)
                for (k, v) in ping ?? [:] {
                    try cx.assert(state.ping?[k] == v, "ping key \(k) lost in serverAck round-trip")
                }

            case let .ping(payload):
                cx.collect("ping")
                let wire = try SyncPlayFrames.ping(payload)
                let decoded = try SyncPlayFrames.decode(wire)
                try cx.assert(decoded == .ping(payload), "ping payload mismatch: \(decoded) != \(payload)")

            case let .pong(payload):
                cx.collect("pong")
                let wire = try SyncPlayFrames.pong(payload)
                let decoded = try SyncPlayFrames.decode(wire)
                try cx.assert(decoded == .pong(payload), "pong payload mismatch: \(decoded) != \(payload)")

            case .list:
                cx.collect("list")
                let wire = try SyncPlayFrames.list()
                let decoded = try SyncPlayFrames.decode(wire)
                try cx.assert(decoded == .list([:]))

            case let .chat(id, body, nowMs):
                cx.collect("chat")
                let wire = try SyncPlayFrames.chat(id: id, body: body, nowMs: nowMs)
                let decoded = try SyncPlayFrames.decode(wire)
                guard case let .chat(social) = decoded else {
                    try cx.fail("expected .chat, got \(decoded)")
                }
                try cx.assert(social.id == id && social.body == body && social.sentAtMs == nowMs)

            case let .reaction(id, emoji, nowMs):
                cx.collect("reaction")
                let wire = try SyncPlayFrames.reaction(id: id, emoji: emoji, nowMs: nowMs)
                let decoded = try SyncPlayFrames.decode(wire)
                guard case let .reaction(social) = decoded else {
                    try cx.fail("expected .reaction, got \(decoded)")
                }
                try cx.assert(social.id == id && social.emoji == emoji && social.sentAtMs == nowMs)
            }
        }
    }

    @Test(.tearProperty())
    func leaderElectionOrderingDeterminismAndCapabilityFiltering() throws {
        try checkProperty(LeaderInput.gen) { cx, input in
            let ordered = LeaderElection.order(input.candidates)
            let permuted = zip(input.candidates, input.shuffleKeys)
                .sorted { $0.1 < $1.1 }
                .map(\.0)
            let orderedPermuted = LeaderElection.order(permuted)

            // Permutation invariance (determinism).
            try cx.assert(ordered == orderedPermuted, "leader election order depended on input permutation")

            // Presence filtering.
            let expectedPresentCount = input.candidates.filter(\.isPresent).count
            try cx.assert(ordered.count == expectedPresentCount, "order must contain all and only present candidates")
            try cx.assert(ordered.allSatisfy(\.isPresent), "absent candidate appeared in leader order")

            // Total order invariants: capability first, then plexUserID ascending, then UTF-8 deviceID ascending.
            for idx in ordered.indices.dropLast() {
                let a = ordered[idx]
                let b = ordered[idx + 1]
                let validOrder: Bool
                if a.canCreateRoom != b.canCreateRoom {
                    validOrder = a.canCreateRoom && !b.canCreateRoom
                } else if a.plexUserID != b.plexUserID {
                    validOrder = a.plexUserID < b.plexUserID
                } else {
                    validOrder = !b.deviceID.utf8.lexicographicallyPrecedes(a.deviceID.utf8)
                }
                try cx.assert(validOrder, "order violated between \(a) and \(b)")
            }

            let config = RotationConfig(createStaggerMs: input.staggerMs)
            var eligibleCount = 0
            for candidate in input.candidates {
                let claim = LeaderElection.claim(
                    localDeviceID: candidate.deviceID,
                    candidates: input.candidates,
                    elapsedMs: input.elapsedMs,
                    config: config
                )
                if !candidate.isPresent || !candidate.canCreateRoom {
                    try cx.assert(claim == nil, "ineligible candidate \(candidate) must never receive a claim")
                } else {
                    eligibleCount += 1
                    guard let rank = ordered.firstIndex(where: { $0.deviceID == candidate.deviceID }) else {
                        try cx.fail("present candidate missing from ordered list")
                    }
                    let expectedDelay = LeaderElection.failoverDelayMs(rank: rank, config: config)
                    if input.elapsedMs < expectedDelay {
                        try cx.assert(claim == nil, "claim granted before failover delay \(expectedDelay)")
                    } else {
                        try cx.assert(claim == LeaderClaim(deviceID: candidate.deviceID, rank: rank, delayMs: expectedDelay))
                    }
                }
            }

            cx.collect(eligibleCount == 0 ? "no_eligible_leaders" : "has_eligible_leaders")
        }
    }

    @Test(.tearProperty())
    func mediaStreamMatcherAudioOneToOneNonCollision() throws {
        try checkProperty(AudioMatchInput.gen) { cx, input in
            var matchedTrackIDs: [String] = []
            let validTrackIDs = Set(input.nativeTracks.map(\.id))
            var matchedCount = 0

            for stream in input.plexStreams {
                let firstMatch = MediaStreamMatcher.match(
                    stream: stream,
                    in: input.nativeTracks,
                    plexStreams: input.plexStreams
                )
                let secondMatch = MediaStreamMatcher.match(
                    stream: stream,
                    in: input.nativeTracks,
                    plexStreams: input.plexStreams
                )
                // Determinism.
                try cx.assert(firstMatch == secondMatch, "MediaStreamMatcher.match is non-deterministic")

                if let matched = firstMatch {
                    matchedCount += 1
                    try cx.assert(validTrackIDs.contains(matched.id), "matcher returned track not in nativeTracks")
                    matchedTrackIDs.append(matched.id)
                }
            }

            // Core 1-to-1 invariant: two distinct Plex audio streams NEVER map to the same native AVPlayer track.
            let uniqueMatchedIDs = Set(matchedTrackIDs)
            try cx.assert(
                uniqueMatchedIDs.count == matchedTrackIDs.count,
                "collision detected: \(matchedTrackIDs.count) Plex audio streams mapped to only \(uniqueMatchedIDs.count) unique native tracks (\(matchedTrackIDs))"
            )

            // Raw fallback track index integrity on multi-track assets.
            if input.nativeTracks.count == 1,
               let only = input.nativeTracks.first,
               only.id.hasPrefix("av-audio-track-"),
               input.plexStreams.count > 1 {
                cx.collect("fallback_single_track")
                for (index, stream) in input.plexStreams.enumerated() where index != only.index {
                    let match = MediaStreamMatcher.match(
                        stream: stream,
                        in: input.nativeTracks,
                        plexStreams: input.plexStreams
                    )
                    try cx.assert(
                        match == nil,
                        "fallback track \(only.id) (index \(only.index)) falsely matched stream at index \(index)"
                    )
                }
            } else if matchedCount == 0 {
                cx.collect("no_matches")
            } else if matchedCount == input.plexStreams.count {
                cx.collect("all_matched")
            } else {
                cx.collect("partial_matched")
            }
        }
    }

    @Test(.tearProperty())
    func livenessWatchdogTimelyInboundPingOrderingAndBlackholeTimeout() throws {
        try checkProperty(WatchdogScheduleInput.gen) { cx, input in
            let budget = input.idlePingMs + input.pongTimeoutMs

            // 1. Timely inbound schedule: while inbound frames arrive strictly within
            //    `idlePingMs + pongTimeoutMs`, the watchdog NEVER times out.
            var timely = SyncPlayLivenessWatchdog(
                idlePingMs: input.idlePingMs,
                pongTimeoutMs: input.pongTimeoutMs,
                startedAtMs: input.startedAtMs
            )
            var timelyNow = input.startedAtMs
            var timelyLastInbound = input.startedAtMs
            for step in input.timelySteps {
                switch step {
                case let .tick(deltaMs):
                    let candidate = timelyNow + deltaMs
                    if candidate - timelyLastInbound >= budget {
                        let refreshAt = timelyLastInbound + budget - 1
                        timelyNow = max(timelyNow, refreshAt)
                        timely.recordInbound(nowMs: timelyNow)
                        timelyLastInbound = timelyNow
                    } else {
                        timelyNow = candidate
                    }
                    let action = timely.poll(nowMs: timelyNow)
                    try cx.assert(action != .timedOut, "watchdog timed out despite timely inbound within \(budget)ms")
                    if action == .sendPing {
                        try cx.assert(timelyNow - timelyLastInbound >= input.idlePingMs, "sendPing fired before idlePingMs")
                        cx.collect("timely_ping")
                    }
                case let .inbound(deltaMs):
                    let candidate = timelyNow + deltaMs
                    timelyNow = min(candidate, timelyLastInbound + budget - 1)
                    timely.recordInbound(nowMs: timelyNow)
                    timelyLastInbound = timelyNow
                    try cx.assert(timely.state == .healthy(lastInboundMs: timelyNow))
                case .blackhole:
                    break
                }
            }
            // Boundary check: ping at idlePingMs, survive pongTimeoutMs - 1, then recover on inbound.
            timelyNow = max(timelyNow, timelyLastInbound + input.idlePingMs)
            let boundaryPing = timely.poll(nowMs: timelyNow)
            if case .awaitingPong(let pingSentAt) = timely.state {
                let beforeDeadline = pingSentAt + input.pongTimeoutMs - 1
                timelyNow = max(timelyNow, beforeDeadline)
                try cx.assert(timely.poll(nowMs: timelyNow) == .none, "timed out 1ms before pongTimeoutMs")
                timely.recordInbound(nowMs: timelyNow)
                try cx.assert(timely.state == .healthy(lastInboundMs: timelyNow), "inbound before deadline must restore healthy")
            } else {
                try cx.fail("expected awaitingPong after idlePingMs, got \(boundaryPing) / \(timely.state)")
            }

            // 2. Arbitrary mixed schedule: `.sendPing` ALWAYS precedes `.timedOut`, pings are
            //    never spammed while awaiting pong, and timeout never fires before full budget.
            var mixed = SyncPlayLivenessWatchdog(
                idlePingMs: input.idlePingMs,
                pongTimeoutMs: input.pongTimeoutMs,
                startedAtMs: input.startedAtMs
            )
            var nowMs = input.startedAtMs
            var lastInboundMs = input.startedAtMs
            var pingSentAtMs: UInt64?
            var hasTimedOut = false

            for step in input.mixedSteps {
                switch step {
                case let .tick(deltaMs):
                    nowMs += deltaMs
                    let action = mixed.poll(nowMs: nowMs)
                    switch action {
                    case .none:
                        try cx.assert(!hasTimedOut, "timed-out watchdog must not return .none")
                        if let pingAt = pingSentAtMs {
                            try cx.assert(nowMs - pingAt < input.pongTimeoutMs, "failed to time out once pongTimeoutMs elapsed")
                        } else {
                            try cx.assert(nowMs - lastInboundMs < input.idlePingMs, "failed to send ping once idlePingMs elapsed")
                        }
                    case .sendPing:
                        try cx.assert(!hasTimedOut, "timed-out watchdog must not emit .sendPing")
                        try cx.assert(pingSentAtMs == nil, "watchdog emitted duplicate .sendPing while already awaiting pong")
                        try cx.assert(nowMs - lastInboundMs >= input.idlePingMs, ".sendPing fired before idlePingMs elapsed")
                        pingSentAtMs = nowMs
                        cx.collect("mixed_send_ping")
                    case .timedOut:
                        if !hasTimedOut {
                            guard let pingAt = pingSentAtMs else {
                                try cx.fail(".timedOut emitted without a preceding .sendPing")
                            }
                            try cx.assert(nowMs - pingAt >= input.pongTimeoutMs, ".timedOut fired before pongTimeoutMs elapsed")
                            try cx.assert(nowMs - lastInboundMs >= budget, ".timedOut fired before idlePingMs + pongTimeoutMs")
                            hasTimedOut = true
                            cx.collect("mixed_timed_out")
                        }
                    }

                case let .inbound(deltaMs):
                    nowMs += deltaMs
                    mixed.recordInbound(nowMs: nowMs)
                    if !hasTimedOut {
                        lastInboundMs = nowMs
                        pingSentAtMs = nil
                        try cx.assert(mixed.state == .healthy(lastInboundMs: nowMs))
                        cx.collect("mixed_inbound_reset")
                    } else {
                        try cx.assert(mixed.state == .timedOut, "recordInbound must not revive a timed-out watchdog")
                    }

                case let .blackhole(idleExtraMs, pongExtraMs):
                    if !hasTimedOut {
                        if pingSentAtMs == nil {
                            nowMs = max(nowMs, lastInboundMs + input.idlePingMs) + idleExtraMs
                            let pingAction = mixed.poll(nowMs: nowMs)
                            try cx.assert(pingAction == .sendPing, "prolonged silence must emit .sendPing before .timedOut")
                            pingSentAtMs = nowMs
                        }
                        nowMs = max(nowMs, (pingSentAtMs ?? nowMs) + input.pongTimeoutMs) + pongExtraMs
                        let timeoutAction = mixed.poll(nowMs: nowMs)
                        try cx.assert(timeoutAction == .timedOut, "prolonged silence after ping must trigger .timedOut")
                        hasTimedOut = true
                        cx.collect("mixed_blackhole_timeout")
                    }
                }
            }

            // 3. Prolonged silence after reset ALWAYS emits `.sendPing` first (even on a single
            //    giant clock jump past `idlePingMs + pongTimeoutMs`), then `.timedOut`.
            mixed.reset(nowMs: nowMs)
            try cx.assert(mixed.state == .healthy(lastInboundMs: nowMs))
            nowMs += input.idlePingMs + input.blackholeIdleExtraMs
            try cx.assert(mixed.poll(nowMs: nowMs) == .sendPing, "first poll after prolonged silence must emit .sendPing")
            nowMs += input.pongTimeoutMs + input.blackholePongExtraMs
            try cx.assert(mixed.poll(nowMs: nowMs) == .timedOut, "second poll after pongTimeoutMs must emit .timedOut")
            try cx.assert(mixed.nextDeadlineMs() == nil)
        }
    }
}
