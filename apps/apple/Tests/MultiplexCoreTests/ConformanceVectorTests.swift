import Foundation
import Testing
@testable import MultiplexCore

/// `spec/conformance/syncplay.vectors.json`, loaded straight from the repo so every runtime
/// is checked against the same golden file.
struct Vectors: Decodable {
    struct Drift: Decodable {
        let softThresholdMs: UInt64
        let hardSeekThresholdMs: UInt64
        let minRate: Double
        let maxRate: Double
        let pausedSeekThresholdMs: UInt64
    }

    struct Initial: Decodable {
        let localDeviceId: String
        let commandId: UInt64
        let authority: String
        let paused: Bool
        let positionMs: UInt64
        let lastUpdateMs: UInt64
        let playbackRate: Double?
    }

    struct Event: Decodable {
        let kind: String
        let nowMs: UInt64
        let fromDeviceId: String?
        let commandId: UInt64?
        let paused: Bool?
        let positionMs: UInt64
        let localPositionMs: UInt64?
    }

    struct Expect: Decodable {
        let accepted: Bool
        let commandId: UInt64
        let paused: Bool
        let positionMs: UInt64
        let action: String
        let playbackRate: Double
    }

    struct SyncplayVector: Decodable {
        let id: String
        let initial: Initial
        let event: Event
        let expect: Expect
    }

    struct LeaderVector: Decodable {
        let id: String
        let participants: [LeaderCandidate]
        let expectOrder: [String]
    }

    struct SocialEvent: Decodable {
        let kind: String
        let id: String
        let userId: UInt64
        let author: String?
        let body: String?
        let emoji: String?
        let sentAtMs: UInt64
    }

    struct SocialVector: Decodable {
        let id: String
        let maxMessages: Int
        let events: [SocialEvent]
        let expectChatIds: [String]
        let expectLastReactionEmoji: String
    }

    let version: String
    let protocolVersion: String
    let drift: Drift
    let rotation: RotationConfig
    let syncplayVectors: [SyncplayVector]
    let leaderElectionVectors: [LeaderVector]
    let socialVectors: [SocialVector]

    static func load() throws -> Vectors {
        let root = URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent() // MultiplexCoreTests
            .deletingLastPathComponent() // Tests
            .deletingLastPathComponent() // apple
            .deletingLastPathComponent() // apps
            .deletingLastPathComponent() // repo root
        let file = root.appendingPathComponent("spec/conformance/syncplay.vectors.json")
        return try JSONDecoder().decode(Vectors.self, from: Data(contentsOf: file))
    }
}

@Suite("Conformance vectors")
struct ConformanceVectorTests {
    let vectors: Vectors

    init() throws {
        vectors = try Vectors.load()
    }

    @Test func sharedConfigMatchesCoreDefaults() {
        #expect(vectors.version == "2.1.0")
        #expect(vectors.protocolVersion == SyncPlayFrames.protocolVersion)
        let drift = DriftConfig(
            softThresholdMs: vectors.drift.softThresholdMs,
            hardSeekThresholdMs: vectors.drift.hardSeekThresholdMs,
            minRate: vectors.drift.minRate,
            maxRate: vectors.drift.maxRate,
            pausedSeekThresholdMs: vectors.drift.pausedSeekThresholdMs
        )
        #expect(drift == .standard)
        #expect(vectors.rotation == .standard)
    }

    @Test func everySyncplayVectorPasses() throws {
        #expect(vectors.syncplayVectors.count == 11)
        for vector in vectors.syncplayVectors {
            let authority: Authority
            switch vector.initial.authority {
            case "confirmed": authority = .confirmed
            case "claimed": authority = .claimed
            default:
                Issue.record("\(vector.id): unknown authority \(vector.initial.authority)")
                continue
            }
            var machine = SyncplayMachine(
                localDeviceID: vector.initial.localDeviceId,
                commandID: vector.initial.commandId,
                paused: vector.initial.paused,
                positionMs: vector.initial.positionMs,
                lastUpdateMs: vector.initial.lastUpdateMs,
                playbackRate: vector.initial.playbackRate ?? 1.0,
                authority: authority
            )
            let e = vector.event
            let event: SyncplayEvent
            switch e.kind {
            case "remote_state":
                let commandID = try #require(e.commandId, "\(vector.id): remote_state needs commandId")
                let paused = try #require(e.paused as Bool?, "\(vector.id): remote_state needs paused")
                event = .remoteState(
                    nowMs: e.nowMs,
                    fromDeviceID: e.fromDeviceId,
                    commandID: commandID,
                    paused: paused,
                    positionMs: e.positionMs,
                    localPositionMs: e.localPositionMs
                )
            case "local_seek":
                event = .localSeek(nowMs: e.nowMs, positionMs: e.positionMs)
            case "local_pause":
                event = .localPause(nowMs: e.nowMs, positionMs: e.positionMs)
            case "local_play":
                event = .localPlay(nowMs: e.nowMs, positionMs: e.positionMs)
            default:
                Issue.record("\(vector.id): unknown event kind \(e.kind); no vector may be skipped")
                continue
            }
            let outcome = machine.apply(event)
            #expect(outcome.accepted == vector.expect.accepted, "\(vector.id)")
            #expect(outcome.commandID == vector.expect.commandId, "\(vector.id)")
            #expect(outcome.paused == vector.expect.paused, "\(vector.id)")
            #expect(outcome.positionMs == vector.expect.positionMs, "\(vector.id)")
            #expect(outcome.action.tag == vector.expect.action, "\(vector.id)")
            #expect(abs(outcome.playbackRate - vector.expect.playbackRate) < 1e-9, "\(vector.id)")
        }
    }

    @Test func softNudgeHoldIsBoundedAndClosesTheDrift() {
        let config = DriftConfig.standard
        let hold = config.nudgeHoldMs(rate: 1.015, driftMs: 200)
        #expect(abs(Double(hold) * 0.015 - 200) < 1)
        #expect(hold <= config.maxNudgeMs)
        #expect(config.nudgeHoldMs(rate: 1.0, driftMs: 200) == 0)
    }

    @Test func softNudgeStaysWithinRateBounds() {
        var machine = SyncplayMachine(localDeviceID: "dev-a", commandID: 8, paused: false, positionMs: 60000, lastUpdateMs: 20000)
        let outcome = machine.apply(.remoteState(nowMs: 20000, fromDeviceID: "dev-b", commandID: 9, paused: false, positionMs: 60180))
        guard case let .softNudge(rate, driftMs) = outcome.action else {
            Issue.record("expected soft_nudge, got \(outcome.action.tag)")
            return
        }
        #expect(driftMs == 180)
        #expect(abs(rate - 1.0135) < 1e-9)
    }

    @Test func everyLeaderVectorPasses() {
        #expect(!vectors.leaderElectionVectors.isEmpty)
        for vector in vectors.leaderElectionVectors {
            #expect(LeaderElection.order(vector.participants).map(\.deviceID) == vector.expectOrder, "\(vector.id)")
        }
    }

    @Test func leaderClaimsAreRankStaggered() {
        let candidates = vectors.leaderElectionVectors.flatMap(\.participants)
        #expect(LeaderElection.claim(localDeviceID: "rune-1", candidates: candidates, elapsedMs: 0)?.rank == 0)
        #expect(LeaderElection.claim(localDeviceID: "web-2", candidates: candidates, elapsedMs: 7999) == nil)
        #expect(LeaderElection.claim(localDeviceID: "web-2", candidates: candidates, elapsedMs: 8000)?.delayMs == 8000)
        #expect(LeaderElection.claim(localDeviceID: "gc-1", candidates: candidates, elapsedMs: 60000) == nil)
        #expect(LeaderElection.claim(localDeviceID: "ios-1", candidates: candidates, elapsedMs: 60000) == nil)
        #expect(LeaderElection.failoverDelayMs(rank: 2) == 16000)
    }

    @Test func everySocialVectorPasses() {
        #expect(!vectors.socialVectors.isEmpty)
        for vector in vectors.socialVectors {
            var log = SocialLog(maxMessages: vector.maxMessages, maxReactions: 8)
            for event in vector.events {
                switch event.kind {
                case "chat":
                    log.push(ChatMessage(id: event.id, userID: event.userId, author: event.author ?? "", body: event.body ?? "", sentAtMs: event.sentAtMs))
                case "reaction":
                    log.push(Reaction(id: event.id, userID: event.userId, author: event.author ?? "", emoji: event.emoji ?? "", sentAtMs: event.sentAtMs))
                default:
                    Issue.record("\(vector.id): unknown social event kind \(event.kind)")
                }
            }
            #expect(log.messages.map(\.id) == vector.expectChatIds, "\(vector.id)")
            #expect(log.lastReaction?.emoji == vector.expectLastReactionEmoji, "\(vector.id)")
        }
    }

    @Test func reactionsExpireAndStayBounded() {
        var log = SocialLog(maxMessages: 4, maxReactions: 2)
        log.push(Reaction(id: "r1", userID: 1, author: "a", emoji: "popcorn", sentAtMs: 0, expiresAtMs: 100))
        log.push(Reaction(id: "r2", userID: 1, author: "a", emoji: "fire", sentAtMs: 0, expiresAtMs: 500))
        log.push(Reaction(id: "r3", userID: 1, author: "a", emoji: "heart", sentAtMs: 0))
        #expect(log.reactions.map(\.id) == ["r2", "r3"])
        let replayed = log.push(Reaction(id: "r3", userID: 1, author: "a", emoji: "heart", sentAtMs: 0))
        #expect(!replayed)
        log.pruneExpiredReactions(at: 500)
        #expect(log.reactions.map(\.id) == ["r3"])
    }
}
