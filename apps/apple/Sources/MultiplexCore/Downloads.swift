import Foundation

/// Collision-free download key scoped by Plex Home profile, PMS machine identifier,
/// and item rating key. Switching profiles never exposes another profile's downloads,
/// and colliding rating keys across different servers never resolve to the wrong file.
public struct DownloadKey: Codable, Sendable, Hashable {
    public let profileUUID: String
    public let serverMachineIdentifier: String
    public let ratingKey: String

    public init(profileUUID: String, serverMachineIdentifier: String, ratingKey: String) {
        self.profileUUID = profileUUID
        self.serverMachineIdentifier = serverMachineIdentifier
        self.ratingKey = ratingKey
    }

    /// Canonical, bijective identifier used in manifests and task tables.
    public var storageID: String {
        "v2:\(Self.escapeComponent(profileUUID)):\(Self.escapeComponent(serverMachineIdentifier)):\(Self.escapeComponent(ratingKey))"
    }

    /// Filesystem-safe, collision-free stem combining readable prefixes with a 64-bit hash
    /// of the canonical `storageID`.
    public var fileStem: String {
        let p = Self.sanitizedPrefix(profileUUID, maxLength: 16)
        let s = Self.sanitizedPrefix(serverMachineIdentifier, maxLength: 16)
        let r = Self.sanitizedPrefix(ratingKey, maxLength: 24)
        let hash = Self.fnv1a64Hex(storageID)
        return "\(p)_\(s)_\(r)_\(hash)"
    }

    /// Returns `true` only when `profileUUID` matches and, if provided, `serverMachineIdentifier` matches.
    public func belongsTo(profileUUID: String?, serverMachineIdentifier: String? = nil) -> Bool {
        guard let profileUUID, !profileUUID.isEmpty, self.profileUUID == profileUUID else {
            return false
        }
        if let serverMachineIdentifier {
            return !serverMachineIdentifier.isEmpty && self.serverMachineIdentifier == serverMachineIdentifier
        }
        return true
    }

    private static let unescapedAllowed: CharacterSet = {
        var set = CharacterSet.alphanumerics
        set.insert(charactersIn: "-._")
        return set
    }()

    private static func escapeComponent(_ raw: String) -> String {
        raw.addingPercentEncoding(withAllowedCharacters: unescapedAllowed) ?? raw
    }

    private static func sanitizedPrefix(_ raw: String, maxLength: Int) -> String {
        let allowed = CharacterSet.alphanumerics.union(CharacterSet(charactersIn: "-_"))
        let cleaned = String(raw.unicodeScalars.map { allowed.contains($0) ? Character($0) : "_" })
        let trimmed = String(cleaned.prefix(maxLength))
        return trimmed.isEmpty ? "x" : trimmed
    }

    private static func fnv1a64Hex(_ input: String) -> String {
        var hash: UInt64 = 0xcbf29ce484222325
        for byte in input.utf8 {
            hash ^= UInt64(byte)
            hash &*= 0x100000001b3
        }
        let hex = String(hash, radix: 16, uppercase: false)
        return String(repeating: "0", count: max(0, 16 - hex.count)) + hex
    }
}

/// Playback progress persisted locally while offline and flushed to PMS
/// (`/:/timeline` and `/:/scrobble`) automatically once the user reconnects.
public struct OfflinePlaybackProgress: Codable, Sendable, Equatable, Identifiable {
    public static let autoScrobbleThreshold = 0.90

    public let key: DownloadKey
    public let title: String
    public var positionMs: UInt64
    public var durationMs: UInt64
    public var scrobbled: Bool
    public var updatedAt: Date

    public var id: String { key.storageID }

    public var shouldScrobble: Bool {
        if scrobbled { return true }
        guard durationMs > 0 else { return false }
        return Double(positionMs) / Double(durationMs) >= Self.autoScrobbleThreshold
    }

    public init(
        key: DownloadKey,
        title: String,
        positionMs: UInt64,
        durationMs: UInt64,
        scrobbled: Bool,
        updatedAt: Date = Date()
    ) {
        self.key = key
        self.title = title
        self.positionMs = positionMs
        self.durationMs = durationMs
        self.scrobbled = scrobbled
        self.updatedAt = updatedAt
    }
}
