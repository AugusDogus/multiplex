#if os(iOS) || os(tvOS)
import Foundation
import MultiplexCore
import Observation
import os

public struct DownloadEntry: Codable, Sendable, Equatable, Identifiable {
    public let key: DownloadKey
    public let serverName: String?
    public internal(set) var item: MediaItem
    public var status: DownloadStatus
    public let addedAt: Date
    /// The server's converted copy, until this device has it and the server has dropped it.
    var copy: OfflineConversion?
    /// The file that has begun to arrive.
    var version: FileVersion?

    public var id: String { key.storageID }

    var isComplete: Bool {
        if case .completed = status { true } else { false }
    }

    public init(
        key: DownloadKey,
        serverName: String? = nil,
        item: MediaItem,
        status: DownloadStatus,
        addedAt: Date = Date()
    ) {
        self.key = key
        self.serverName = serverName
        self.item = item
        self.status = status
        self.addedAt = addedAt
    }
}

/// Stores verified Plex media parts under `Application Support/Multiplex/Downloads/`, and on Apple TV under
/// `Caches/Multiplex/Downloads/`: everything an app keeps there has to be the system's to clear while the app
/// is not running. They are told apart by `(profileUUID, serverMachineIdentifier, ratingKey)`. It also keeps
/// the places in what was watched, until their servers know them. `DownloadQueue.swift` fetches the files.
@MainActor
@Observable
public final class DownloadsManager {
    public typealias Status = DownloadStatus
    public typealias Entry = DownloadEntry

    public private(set) var activeProfileUUID: String?
    public private(set) var activeServerMachineIdentifier: String?
    var allEntries: [Entry] = []
    /// Downloads that wait for their server, though it is their turn.
    var unanswered: Set<String> = []
    public private(set) var pendingProgress: [OfflinePlaybackProgress] = []

    /// The account's servers that answer. Downloads from any other wait.
    @ObservationIgnored var servers: [VerifiedServer] = [] { didSet { pump() } }
    /// A download has heard nothing from its server, by machine identifier, for a while.
    @ObservationIgnored var onServerSilent: ((String) -> Void)?
    @ObservationIgnored let context: PlexContext
    @ObservationIgnored let transfers: FileTransfers
    #if os(iOS)
    @ObservationIgnored let notices = DownloadNotices()
    #endif
    /// What the system is fetching: the transfer's number and when it last moved.
    @ObservationIgnored var running: [String: (number: Int, movedAt: ContinuousClock.Instant)] = [:]
    /// Conversions being watched.
    @ObservationIgnored var watches: [String: Task<Void, Never>] = [:]
    @ObservationIgnored var patience: [String: DownloadPatience] = [:]
    @ObservationIgnored var dropping: Set<String> = []
    /// Downloads whose file is not the one the library knows. The server's word counts for them.
    @ObservationIgnored var startedOver: Set<String> = []
    /// Downloads whose title is being looked up again.
    @ObservationIgnored var renewing: Set<String> = []
    /// Whether the transfers of the last start are known yet, and which of them ended before that.
    @ObservationIgnored var isOpen = false
    @ObservationIgnored var endedEarly: Set<Int> = []
    @ObservationIgnored var isLeaving = false
    @ObservationIgnored let downloadsDirectory: URL
    @ObservationIgnored private let manifestURL: URL
    @ObservationIgnored private let progressURL: URL
    nonisolated static let log = Logger(subsystem: "gg.multiplex", category: "DownloadsManager")

    init(context: PlexContext) {
        self.context = context
        #if os(tvOS)
        let place = FileManager.SearchPathDirectory.cachesDirectory
        #else
        let place = FileManager.SearchPathDirectory.applicationSupportDirectory
        #endif
        let base = FileManager.default.urls(for: place, in: .userDomainMask).first
            ?? FileManager.default.temporaryDirectory
        let dir = base
            .appendingPathComponent("Multiplex", isDirectory: true)
            .appendingPathComponent("Downloads", isDirectory: true)
        self.downloadsDirectory = dir
        self.transfers = FileTransfers(directory: dir)
        self.manifestURL = dir.appendingPathComponent("manifest.json", isDirectory: false)
        self.progressURL = dir.appendingPathComponent("offline-progress.json", isDirectory: false)
        ensureDirectoryExists()
        loadManifest()
        noticeRemovedFiles()
        loadPendingProgress()
        removeStrayParts()
        openQueue()
    }

    /// Updates the active Plex Home profile and server scope. Switching profiles immediately
    /// hides every download belonging to other profiles.
    public func setScope(profileUUID: String?, serverMachineIdentifier: String?) {
        let cleanedProfile = profileUUID?.trimmingCharacters(in: .whitespacesAndNewlines)
        let cleanedServer = serverMachineIdentifier?.trimmingCharacters(in: .whitespacesAndNewlines)
        let profile = (cleanedProfile?.isEmpty == false) ? cleanedProfile : nil
        // The servers known so far were opened with the token of the profile that was left.
        if profile != activeProfileUUID { servers = [] }
        activeProfileUUID = profile
        activeServerMachineIdentifier = (cleanedServer?.isEmpty == false) ? cleanedServer : nil
        if activeProfileUUID != nil { parkOtherProfiles() }
        pump()
    }

    /// All download entries belonging to the active Plex Home profile.
    public var entries: [Entry] {
        guard let activeProfileUUID else { return [] }
        return allEntries.filter { $0.key.belongsTo(profileUUID: activeProfileUUID) }
    }

    /// Completed download entries belonging to the active Plex Home profile.
    public var completedEntries: [Entry] {
        entries.filter(\.isComplete)
    }

    public func entry(for key: DownloadKey) -> Entry? {
        guard key.belongsTo(profileUUID: activeProfileUUID) else { return nil }
        return allEntries.first { $0.key == key }
    }

    public func entry(for ratingKey: String, serverMachineIdentifier: String? = nil) -> Entry? {
        guard let activeProfileUUID,
              let serverID = serverMachineIdentifier ?? activeServerMachineIdentifier,
              !serverID.isEmpty
        else { return nil }
        let key = DownloadKey(
            profileUUID: activeProfileUUID,
            serverMachineIdentifier: serverID,
            ratingKey: ratingKey
        )
        return entry(for: key)
    }

    /// Returns the local `file://` URL when the exact scoped download completed and still exists on disk.
    public func localFileURL(for key: DownloadKey) -> URL? {
        guard let entry = entry(for: key),
              case let .completed(fileName, _) = entry.status
        else { return nil }
        let fileURL = downloadsDirectory.appendingPathComponent(fileName, isDirectory: false)
        guard FileManager.default.fileExists(atPath: fileURL.path) else { return nil }
        return fileURL
    }

    // MARK: Offline Resume & Progress Persistence

    public func offlineProgress(for key: DownloadKey) -> OfflinePlaybackProgress? {
        guard key.belongsTo(profileUUID: activeProfileUUID) else { return nil }
        return pendingProgress.first { $0.key == key }
    }

    public func pendingProgress(
        forProfile profileUUID: String,
        serverMachineIdentifier: String? = nil
    ) -> [OfflinePlaybackProgress] {
        pendingProgress.filter {
            $0.key.belongsTo(profileUUID: profileUUID, serverMachineIdentifier: serverMachineIdentifier)
        }
    }

    /// Flushes locally recorded offline progress strictly to each record's owning PMS
    /// (`key.serverMachineIdentifier == server.machineIdentifier`), leaving records for
    /// other servers or profiles intact.
    @discardableResult
    public func flushPendingOfflineProgress(
        profileUUID: String,
        servers: [VerifiedServer],
        context: PlexContext,
        playing: DownloadKey?
    ) async -> [OfflineProgressFlushFailure] {
        let pending = pendingProgress(forProfile: profileUUID)
        guard !pending.isEmpty else { return [] }
        let snapshotsByKey = Dictionary(pending.map { ($0.key, $0.updatedAt) }, uniquingKeysWith: { _, latest in latest })
        let result = await OfflinePlaybackProgress.flush(
            pending,
            profileUUID: profileUUID,
            servers: servers,
            context: context,
            playing: playing
        )
        for key in result.flushedKeys {
            if let flushedAt = snapshotsByKey[key],
               let current = pendingProgress.first(where: { $0.key == key }),
               current.updatedAt > flushedAt {
                continue
            }
            clearOfflineProgress(for: key)
        }
        return result.failures
    }

    public func recordOfflineProgress(
        key: DownloadKey,
        title: String,
        positionMs: UInt64,
        durationMs: UInt64,
        isAtEnd: Bool,
        known: KnownPlace?
    ) {
        guard durationMs > 0 else { return }
        let clampedPosition = min(positionMs, durationMs)
        let kept = pendingProgress.first { $0.key == key }
        let wasFinished = kept?.isFinished ?? false
        let updated = OfflinePlaybackProgress(
            key: key,
            title: title,
            positionMs: clampedPosition,
            durationMs: durationMs,
            isFinished: isAtEnd || wasFinished,
            isAtEnd: isAtEnd,
            updatedAt: Date(),
            known: known ?? kept?.known
        )
        if let idx = pendingProgress.firstIndex(where: { $0.key == key }) {
            pendingProgress[idx] = updated
        } else {
            pendingProgress.append(updated)
        }
        savePendingProgress()
    }

    /// Settles what a delivered report covered: the place, and a finished viewing too when Plex
    /// counted one for it.
    func acknowledgeProgress(for key: DownloadKey, isWatched: Bool, positionMs: UInt64) {
        guard let current = pendingProgress.first(where: { $0.key == key }) else { return }
        guard current.isFinished, !isWatched else { return clearOfflineProgress(for: key) }
        recordOfflineProgress(key: key, title: current.title, positionMs: positionMs, durationMs: current.durationMs, isAtEnd: false, known: current.known)
    }

    public func clearOfflineProgress(for key: DownloadKey) {
        pendingProgress.removeAll { $0.key == key }
        savePendingProgress()
    }

    // MARK: Manifest Persistence

    /// Moves a download along that is still there, whatever became of it meanwhile.
    func update(_ id: String, _ change: (inout Entry) -> Void) {
        guard let index = allEntries.firstIndex(where: { $0.id == id }) else { return }
        change(&allEntries[index])
    }

    func upsert(_ entry: Entry) {
        if let idx = allEntries.firstIndex(where: { $0.key == entry.key }) {
            allEntries[idx] = entry
        } else {
            allEntries.insert(entry, at: 0)
        }
    }

    func ensureDirectoryExists() {
        do {
            try FileManager.default.createDirectory(at: downloadsDirectory, withIntermediateDirectories: true)
        } catch {
            Self.log.error("Failed to create Downloads directory: \(error.localizedDescription, privacy: .public)")
        }
    }

    private func loadManifest() {
        guard FileManager.default.fileExists(atPath: manifestURL.path) else { return }
        do {
            let data = try Data(contentsOf: manifestURL)
            let decoded = try JSONDecoder().decode([Entry].self, from: data)
            #if os(tvOS)
            allEntries = decoded
            #else
            allEntries = decoded.filter { entry in
                guard case let .completed(fileName, _) = entry.status else { return true }
                return FileManager.default.fileExists(atPath: downloadsDirectory.appendingPathComponent(fileName, isDirectory: false).path)
            }
            #endif
        } catch {
            // Pre-scoping manifests without profileUUID/serverMachineIdentifier are intentionally not loaded
            // so restricted profiles never inherit unscoped items.
            Self.log.error("Ignoring incompatible downloads manifest: \(error.localizedDescription, privacy: .public)")
            allEntries = []
        }
    }

    #if os(tvOS)
    private static let recordsKey = "gg.multiplex.downloads.records"
    private static let progressKey = "gg.multiplex.downloads.progress"
    #endif

    /// Says so of every download whose file the system took to make room, also when it took the list of them.
    func noticeRemovedFiles() {
        #if os(tvOS)
        if allEntries.isEmpty, let data = UserDefaults.standard.data(forKey: Self.recordsKey),
           let records = try? JSONDecoder().decode([DownloadRecord].self, from: data) {
            allEntries = records.map {
                Entry(key: $0.key, serverName: $0.serverName, item: $0.item, status: $0.wasComplete ? .removed : .queued(progress: 0), addedAt: $0.addedAt)
            }
        }
        var hasLost = false
        for (index, entry) in allEntries.enumerated() {
            guard case let .completed(fileName, _) = entry.status,
                  !FileManager.default.fileExists(atPath: downloadsDirectory.appendingPathComponent(fileName, isDirectory: false).path)
            else { continue }
            allEntries[index].status = .removed
            hasLost = true
        }
        if hasLost { saveManifest() }
        #endif
    }

    func saveManifest() {
        #if os(tvOS)
        let records = allEntries.map { entry in
            let wasComplete = switch entry.status {
            case .completed, .removed: true
            case .queued, .preparing, .downloading, .failed: false
            }
            return DownloadRecord(key: entry.key, serverName: entry.serverName, item: entry.item, addedAt: entry.addedAt, wasComplete: wasComplete)
        }
        UserDefaults.standard.set(DownloadRecord.encoded(records), forKey: Self.recordsKey)
        #endif
        do {
            ensureDirectoryExists()
            let data = try JSONEncoder().encode(allEntries)
            try data.write(to: manifestURL, options: .atomic)
        } catch {
            Self.log.error("Failed to save downloads manifest: \(error.localizedDescription, privacy: .public)")
        }
    }

    private func loadPendingProgress() {
        #if os(tvOS)
        // Not with the files: a place must outlast them.
        pendingProgress = UserDefaults.standard.data(forKey: Self.progressKey)
            .flatMap { try? JSONDecoder().decode([OfflinePlaybackProgress].self, from: $0) } ?? []
        #else
        guard FileManager.default.fileExists(atPath: progressURL.path) else { return }
        do {
            let data = try Data(contentsOf: progressURL)
            pendingProgress = try JSONDecoder().decode([OfflinePlaybackProgress].self, from: data)
        } catch {
            Self.log.error("Failed to read offline playback progress: \(error.localizedDescription, privacy: .public)")
            pendingProgress = []
        }
        #endif
    }

    private func savePendingProgress() {
        #if os(tvOS)
        UserDefaults.standard.set(try? JSONEncoder().encode(pendingProgress), forKey: Self.progressKey)
        #else
        do {
            ensureDirectoryExists()
            let data = try JSONEncoder().encode(pendingProgress)
            try data.write(to: progressURL, options: .atomic)
        } catch {
            Self.log.error("Failed to save offline playback progress: \(error.localizedDescription, privacy: .public)")
        }
        #endif
    }

    /// What arrived just as the app was ended, and was never matched to its download.
    private func removeStrayParts() {
        do {
            for file in try FileManager.default.contentsOfDirectory(at: downloadsDirectory, includingPropertiesForKeys: nil) where file.pathExtension == "part" {
                Self.removeFileIfPresent(file)
            }
        } catch {
            Self.log.error("Could not look for stray downloads: \(error.localizedDescription, privacy: .public)")
        }
    }

    nonisolated static func removeFileIfPresent(_ url: URL) {
        if FileManager.default.fileExists(atPath: url.path) {
            do {
                try FileManager.default.removeItem(at: url)
            } catch {
                log.error("Failed to remove download file: \(error.localizedDescription, privacy: .public)")
            }
        }
    }

    static func sanitizedExtension(_ container: String?) -> String {
        let raw = (container ?? "mp4").lowercased()
        let allowed = CharacterSet.alphanumerics
        let cleaned = String(raw.unicodeScalars.filter { allowed.contains($0) })
        return cleaned.isEmpty ? "mp4" : cleaned
    }
}
#endif
