import Foundation

/// Episode rotation and failover timings shared with `spec/conformance/syncplay.vectors.json`.
public struct RotationConfig: Sendable, Equatable, Codable {
    public let advanceLeadSeconds: UInt64
    public let minPlaybackSeconds: UInt64
    public let endThresholdSeconds: Double
    public let createStaggerMs: UInt64
    public let everyoneJoinedGraceMs: UInt64
    public let maxRoomAgeMs: UInt64

    public init(
        advanceLeadSeconds: UInt64 = 45,
        minPlaybackSeconds: UInt64 = 5,
        endThresholdSeconds: Double = 0.5,
        createStaggerMs: UInt64 = 8000,
        everyoneJoinedGraceMs: UInt64 = 10000,
        maxRoomAgeMs: UInt64 = 1_800_000
    ) {
        self.advanceLeadSeconds = advanceLeadSeconds
        self.minPlaybackSeconds = minPlaybackSeconds
        self.endThresholdSeconds = endThresholdSeconds
        self.createStaggerMs = createStaggerMs
        self.everyoneJoinedGraceMs = everyoneJoinedGraceMs
        self.maxRoomAgeMs = maxRoomAgeMs
    }

    public static let standard = RotationConfig()
}

/// Participant projection used for deterministic, capability-based leader election
/// (replacing v1's hardcoded device names).
public struct LeaderCandidate: Sendable, Equatable, Codable {
    public let plexUserID: UInt64
    public let deviceID: String
    public let canCreateRoom: Bool
    public let isPresent: Bool

    public init(plexUserID: UInt64, deviceID: String, canCreateRoom: Bool, isPresent: Bool) {
        self.plexUserID = plexUserID
        self.deviceID = deviceID
        self.canCreateRoom = canCreateRoom
        self.isPresent = isPresent
    }

    enum CodingKeys: String, CodingKey {
        case plexUserID = "plexUserId"
        case deviceID = "deviceId"
        case canCreateRoom, isPresent
    }
}

/// Authorization for this client to create the next episode room.
public struct LeaderClaim: Sendable, Equatable {
    public let deviceID: String
    public let rank: Int
    public let delayMs: UInt64
}

public enum LeaderElection {
    /// Present participants ordered by: room-creation capability first, then `plexUserID`
    /// ascending, then `deviceID` by UTF-8 bytes (identical to the Rust and C cores).
    public static func order(_ candidates: [LeaderCandidate]) -> [LeaderCandidate] {
        candidates
            .filter(\.isPresent)
            .sorted { a, b in
                if a.canCreateRoom != b.canCreateRoom { return a.canCreateRoom }
                if a.plexUserID != b.plexUserID { return a.plexUserID < b.plexUserID }
                return a.deviceID.utf8.lexicographicallyPrecedes(b.deviceID.utf8)
            }
    }

    /// Rank-staggered failover delay: `0ms`, `8000ms`, `16000ms`, ...
    public static func failoverDelayMs(rank: Int, config: RotationConfig = .standard) -> UInt64 {
        let (delay, overflow) = UInt64(max(rank, 0)).multipliedReportingOverflow(by: config.createStaggerMs)
        return overflow ? .max : delay
    }

    /// Returns a claim when `localDeviceID` may create the next room after `elapsedMs`.
    public static func claim(
        localDeviceID: String,
        candidates: [LeaderCandidate],
        elapsedMs: UInt64,
        config: RotationConfig = .standard
    ) -> LeaderClaim? {
        let ordered = order(candidates)
        guard let rank = ordered.firstIndex(where: { $0.deviceID == localDeviceID }),
              ordered[rank].canCreateRoom
        else { return nil }
        let delay = failoverDelayMs(rank: rank, config: config)
        guard elapsedMs >= delay else { return nil }
        return LeaderClaim(deviceID: localDeviceID, rank: rank, delayMs: delay)
    }
}
