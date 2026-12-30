import Foundation

public enum DownloadStatus: Codable, Sendable, Equatable {
    /// Waits for its turn, or for the server. What has arrived is kept.
    case queued(progress: Double)
    /// The server is repackaging the file into one this device plays.
    case preparing(progress: Double)
    case downloading(progress: Double)
    case completed(fileName: String, byteCount: Int64)
    case failed(message: String)
    /// It was here, until the system took the file away to make room. Only Apple TV does that.
    case removed

    /// How much of it is done, while it is under way.
    public var progress: Double? {
        switch self {
        case let .queued(progress), let .preparing(progress), let .downloading(progress): progress
        case .completed, .failed, .removed: nil
        }
    }

    /// Whether it takes the viewer to get it, or to get it again.
    public var isFailed: Bool {
        switch self {
        case .failed, .removed: true
        case .queued, .preparing, .downloading, .completed: false
        }
    }

    /// Where the copy stands, in the words every screen uses. `wait` is what holds it up.
    public func summary(waitingFor wait: DownloadWait?) -> String {
        let percent = progress.map { "\(Int(($0 * 100).rounded(.down)))%" } ?? ""
        switch self {
        case .queued(0): return (wait ?? .turn).summary
        case .queued: return "\((wait ?? .turn).summary), \(percent)"
        case .preparing: return "\(wait?.summary ?? "Preparing"), \(percent)"
        case .downloading: return "\(wait?.summary ?? "Downloading"), \(percent)"
        case .completed: return "Downloaded to this device"
        case let .failed(message): return message
        case .removed: return "Apple TV removed this to make room. Download it again to watch it offline."
        }
    }
}

/// What a download that is not moving waits for.
public enum DownloadWait: Sendable, Equatable {
    case turn, network, server

    var summary: String {
        switch self {
        case .turn: "Waiting to download"
        case .network: "Waiting for a network"
        case .server: "Waiting for your Plex server"
        }
    }
}

/// What is remembered of a download apart from its file and all that belongs to it. An Apple TV gives an app
/// next to no room that the system does not clear, so this is only what names the title and finds it again.
public struct DownloadRecord: Codable, Sendable, Equatable {
    /// The settings of an app on Apple TV may hold 500 kB, and it is ended at 1 MB.
    public static let limit = 200_000

    public let key: DownloadKey
    public let serverName: String?
    public let item: MediaItem
    public let addedAt: Date
    /// Whether the whole file was there.
    public let wasComplete: Bool

    public init(key: DownloadKey, serverName: String?, item: MediaItem, addedAt: Date, wasComplete: Bool) {
        self.key = key
        self.serverName = serverName
        self.item = item.outlined()
        self.addedAt = addedAt
        self.wasComplete = wasComplete
    }

    /// As many as there is room for, the newest first.
    public static func encoded(_ records: [DownloadRecord]) -> Data? {
        var records = records.sorted { $0.addedAt > $1.addedAt }
        while !records.isEmpty {
            guard let data = try? JSONEncoder().encode(records) else { return nil }
            if data.count <= limit { return data }
            records.removeLast(max(1, records.count / 10))
        }
        return nil
    }
}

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

    /// Resolves which verified PMS may receive playback reporting, metadata enrichment,
    /// stream selection, or transcode requests for an item.
    ///
    /// When `downloadKey` is set, requests are bound strictly to `downloadKey.serverMachineIdentifier`.
    /// If `activeServer` points at a different server, returns `nil` so progress stays offline under
    /// `downloadKey` instead of corrupting an unrelated item with a colliding `ratingKey` on another server.
    public static func targetServer(
        activeServer: VerifiedServer?,
        downloadKey: DownloadKey?
    ) -> VerifiedServer? {
        guard let activeServer else { return nil }
        guard let downloadKey else { return activeServer }
        return activeServer.machineIdentifier == downloadKey.serverMachineIdentifier ? activeServer : nil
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

/// What a server is known to have had of the viewer's own in a title.
public struct KnownPlace: Codable, Sendable, Equatable {
    public let offsetMs: UInt64
    public let viewCount: Int

    public init(offsetMs: UInt64, viewCount: Int) {
        self.offsetMs = offsetMs
        self.viewCount = viewCount
    }

    public init(_ item: MediaItem) {
        self.init(offsetMs: UInt64(max(0, item.viewOffset ?? 0).whole), viewCount: item.viewCount ?? 0)
    }

    /// Two reports of one place can differ by this much.
    private static let samePlaceMs: UInt64 = 1_000

    func isNear(_ positionMs: UInt64) -> Bool { max(offsetMs, positionMs) - min(offsetMs, positionMs) <= Self.samePlaceMs }

    func isSame(as other: KnownPlace) -> Bool { viewCount == other.viewCount && isNear(other.offsetMs) }
}

/// Playback progress kept on this device while its server does not answer, and sent once that does.
public struct OfflinePlaybackProgress: Codable, Sendable, Equatable, Identifiable {
    public let key: DownloadKey
    public let title: String
    public var positionMs: UInt64
    public var durationMs: UInt64
    /// Whether a viewing got far enough to count since the server last heard.
    public var isFinished: Bool
    /// Whether `positionMs` itself is that far in; `nil` in records saved before this was kept, which
    /// were all judged as videos.
    private var atEnd: Bool?
    public var updatedAt: Date
    /// What the server had when it last answered; `nil` in records from before this was kept.
    public private(set) var known: KnownPlace?

    public var id: String { key.storageID }

    public var isAtEnd: Bool {
        atEnd ?? WatchRule.isWatched(positionMs: positionMs, durationMs: durationMs, isAudio: false)
    }

    /// Where to start playing: `positionMs`, or the beginning again once it counts as watched.
    public var startMs: UInt64 { isAtEnd ? 0 : positionMs }

    enum CodingKeys: String, CodingKey {
        case key, title, positionMs, durationMs, atEnd, updatedAt, known
        case isFinished = "scrobbled"
    }

    public init(
        key: DownloadKey,
        title: String,
        positionMs: UInt64,
        durationMs: UInt64,
        isFinished: Bool,
        isAtEnd: Bool? = nil,
        updatedAt: Date = Date(),
        known: KnownPlace? = nil
    ) {
        self.key = key
        self.title = title
        self.positionMs = positionMs
        self.durationMs = durationMs
        self.isFinished = isFinished
        atEnd = isAtEnd
        self.updatedAt = updatedAt
        self.known = known
    }

    enum Verdict: Equatable {
        case send
        /// The server has it already.
        case arrived
        /// The title was watched or marked elsewhere since.
        case newer
    }

    /// The clocks of two machines can differ by this much.
    private static let clockSkew: TimeInterval = 60

    /// What to do with this record, now that its server says what it has of the title.
    func verdict(_ item: MediaItem) -> Verdict {
        let there = KnownPlace(item)
        if isFinished {
            if let known, there.viewCount > known.viewCount { return .arrived }
        } else if there.offsetMs > 0, there.isNear(positionMs) {
            return .arrived
        }
        if there.isSame(as: known ?? KnownPlace(offsetMs: 0, viewCount: 0)) { return .send }
        // Without a time, or with one as good as the same, what the server has counts as newer: a place
        // lost is better than one overwritten.
        guard let viewedAt = item.lastViewedAt else { return .newer }
        return Date(timeIntervalSince1970: TimeInterval(viewedAt)) + Self.clockSkew < updatedAt ? .send : .newer
    }

    /// Returns the verified server that owns this offline progress record for `profileUUID`,
    /// or `nil` when the record belongs to another profile or its owning server is unavailable.
    public func matchingServer(
        forProfile profileUUID: String?,
        in servers: [VerifiedServer]
    ) -> VerifiedServer? {
        guard key.belongsTo(profileUUID: profileUUID) else { return nil }
        return servers.first { $0.machineIdentifier == key.serverMachineIdentifier }
    }

    /// Sends matching pending progress records to their owning PMS. A finished viewing goes as one
    /// `/:/scrobble`, which is one view; a report from the end as well could count another. A place
    /// that is not at the end goes as a `stopped` `/:/timeline`, after the scrobble, which drops it.
    /// A record is dropped unsent when the server has it already, or has something newer, or no longer has
    /// the title. Records belonging to other profiles or to servers absent from `servers` are skipped untouched
    /// and preserved locally, and so is a finished viewing of `playing`, whose own reports go on.
    public static func flush(
        _ records: [OfflinePlaybackProgress],
        profileUUID: String,
        servers: [VerifiedServer],
        context: PlexContext,
        playing: DownloadKey? = nil
    ) async -> OfflineProgressFlushResult {
        var flushedKeys: [DownloadKey] = []
        var failures: [OfflineProgressFlushFailure] = []
        for record in records {
            guard let targetServer = record.matchingServer(forProfile: profileUUID, in: servers),
                  !(record.isFinished && record.key == playing)
            else { continue }
            do throws(PlexError) {
                let now = try await PlexLibrary.metadata(context, targetServer, ratingKey: record.key.ratingKey, includeMarkers: false)
                guard record.verdict(now) == .send else {
                    flushedKeys.append(record.key)
                    continue
                }
                if record.isFinished {
                    try await PlexLibrary.scrobble(context, targetServer, ratingKey: record.key.ratingKey)
                    // Sending a counted viewing again would count it twice, so its place is not worth a retry.
                    flushedKeys.append(record.key)
                }
                if !record.isFinished || !record.isAtEnd {
                    try await PlexLibrary.timeline(
                        context,
                        targetServer,
                        ratingKey: record.key.ratingKey,
                        state: .stopped,
                        timeMs: record.positionMs,
                        durationMs: record.durationMs
                    )
                    if !record.isFinished { flushedKeys.append(record.key) }
                }
            } catch .httpStatus(_, _, 404), .itemNotFound {
                flushedKeys.append(record.key)
            } catch {
                failures.append(OfflineProgressFlushFailure(key: record.key, error: error))
            }
        }
        return OfflineProgressFlushResult(flushedKeys: flushedKeys, failures: failures)
    }
}

public struct OfflineProgressFlushFailure: Sendable, Equatable {
    public let key: DownloadKey
    public let error: PlexError

    public init(key: DownloadKey, error: PlexError) {
        self.key = key
        self.error = error
    }
}

public struct OfflineProgressFlushResult: Sendable, Equatable {
    public let flushedKeys: [DownloadKey]
    public let failures: [OfflineProgressFlushFailure]

    public init(flushedKeys: [DownloadKey], failures: [OfflineProgressFlushFailure]) {
        self.flushedKeys = flushedKeys
        self.failures = failures
    }
}
