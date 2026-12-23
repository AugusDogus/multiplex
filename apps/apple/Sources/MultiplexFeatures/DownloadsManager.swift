#if os(iOS) || os(tvOS)
import Foundation
import MultiplexCore
import Observation
import os

public enum DownloadStatus: Codable, Sendable, Equatable {
    /// The server is repackaging the file into one this device plays.
    case preparing(progress: Double)
    case downloading(progress: Double)
    case completed(fileName: String, byteCount: Int64)
    case failed(message: String)
}

public struct DownloadEntry: Codable, Sendable, Equatable, Identifiable {
    public let key: DownloadKey
    public let serverName: String?
    public let item: MediaItem
    public var status: DownloadStatus
    public let addedAt: Date

    public var id: String { key.storageID }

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

/// Stores verified Plex media parts under `Application Support/Multiplex/Downloads/`
/// scoped strictly by `(profileUUID, serverMachineIdentifier, ratingKey)`, plus
/// persisted offline playback resume positions flushed on reconnect.
@MainActor
@Observable
public final class DownloadsManager {
    public typealias Status = DownloadStatus
    public typealias Entry = DownloadEntry

    public private(set) var activeProfileUUID: String?
    public private(set) var activeServerMachineIdentifier: String?
    private var allEntries: [Entry] = []
    public private(set) var pendingProgress: [OfflinePlaybackProgress] = []

    @ObservationIgnored private var activeTasks: [String: Task<Void, Never>] = [:]
    @ObservationIgnored private let downloadsDirectory: URL
    @ObservationIgnored private let manifestURL: URL
    @ObservationIgnored private let progressURL: URL
    nonisolated private static let log = Logger(subsystem: "gg.multiplex", category: "DownloadsManager")

    public init() {
        let base = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask).first
            ?? FileManager.default.temporaryDirectory
        let dir = base
            .appendingPathComponent("Multiplex", isDirectory: true)
            .appendingPathComponent("Downloads", isDirectory: true)
        self.downloadsDirectory = dir
        self.manifestURL = dir.appendingPathComponent("manifest.json", isDirectory: false)
        self.progressURL = dir.appendingPathComponent("offline-progress.json", isDirectory: false)
        ensureDirectoryExists()
        loadManifest()
        loadPendingProgress()
    }

    /// Updates the active Plex Home profile and server scope. Switching profiles immediately
    /// hides every download belonging to other profiles.
    public func setScope(profileUUID: String?, serverMachineIdentifier: String?) {
        let cleanedProfile = profileUUID?.trimmingCharacters(in: .whitespacesAndNewlines)
        let cleanedServer = serverMachineIdentifier?.trimmingCharacters(in: .whitespacesAndNewlines)
        activeProfileUUID = (cleanedProfile?.isEmpty == false) ? cleanedProfile : nil
        activeServerMachineIdentifier = (cleanedServer?.isEmpty == false) ? cleanedServer : nil
    }

    /// All download entries belonging to the active Plex Home profile.
    public var entries: [Entry] {
        guard let activeProfileUUID else { return [] }
        return allEntries.filter { $0.key.belongsTo(profileUUID: activeProfileUUID) }
    }

    /// Completed download entries belonging to the active Plex Home profile.
    public var completedEntries: [Entry] {
        entries.filter {
            if case .completed = $0.status { return true }
            return false
        }
    }

    /// Completed download entries scoped to both the active profile and a specific server.
    public func completedEntries(forServer serverMachineIdentifier: String?) -> [Entry] {
        guard let activeProfileUUID, let serverMachineIdentifier, !serverMachineIdentifier.isEmpty else {
            return []
        }
        return allEntries.filter { entry in
            guard entry.key.belongsTo(profileUUID: activeProfileUUID, serverMachineIdentifier: serverMachineIdentifier) else {
                return false
            }
            if case .completed = entry.status { return true }
            return false
        }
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

    public func isDownloaded(_ ratingKey: String, serverMachineIdentifier: String? = nil) -> Bool {
        localFileURL(for: ratingKey, serverMachineIdentifier: serverMachineIdentifier) != nil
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

    /// Returns the local `file://` URL scoped by `(activeProfileUUID, serverMachineIdentifier, ratingKey)`.
    public func localFileURL(for ratingKey: String, serverMachineIdentifier: String? = nil) -> URL? {
        guard let activeProfileUUID,
              let serverID = serverMachineIdentifier ?? activeServerMachineIdentifier,
              !serverID.isEmpty
        else { return nil }
        let key = DownloadKey(
            profileUUID: activeProfileUUID,
            serverMachineIdentifier: serverID,
            ratingKey: ratingKey
        )
        return localFileURL(for: key)
    }

    public func startDownload(_ item: MediaItem, server: VerifiedServer, context: PlexContext, profileUUID: String? = nil) {
        guard let profile = profileUUID ?? activeProfileUUID, !profile.isEmpty else {
            Self.log.error("Refused download for \(item.ratingKey, privacy: .public): no active Plex profile UUID.")
            return
        }
        let key = DownloadKey(
            profileUUID: profile,
            serverMachineIdentifier: server.machineIdentifier,
            ratingKey: item.ratingKey
        )
        guard let found = item.firstPart else {
            upsert(Entry(key: key, serverName: server.name, item: item, status: .failed(message: "No downloadable media file was found.")))
            return
        }
        let taskID = key.storageID
        activeTasks[taskID]?.cancel()

        let stem = key.fileStem
        let converts = OfflineConversion.isNeeded(for: item)
        let tempDestination = downloadsDirectory.appendingPathComponent("\(stem).part", isDirectory: false)

        ensureDirectoryExists()
        upsert(Entry(key: key, serverName: server.name, item: item, status: converts ? .preparing(progress: 0) : .downloading(progress: 0)))
        saveManifest()

        activeTasks[taskID] = Task { [weak self] in
            var conversion: OfflineConversion?
            do {
                let url: URL
                let ext: String
                if converts {
                    let copy = try await OfflineConversion.start(context, server, item: item)
                    conversion = copy
                    try await Self.waitUntilReady(copy, context: context, server: server) { [weak self] progress in
                        self?.updateStatus(for: key, to: .preparing(progress: progress))
                    }
                    url = try copy.fileURL(context, server)
                    ext = copy.fileExtension
                } else {
                    url = try PlexURL.server(
                        server.uri,
                        key: found.part.key,
                        items: [("X-Plex-Token", server.accessToken)],
                        operation: "Download \(item.title)"
                    )
                    ext = Self.sanitizedExtension(found.part.container ?? found.media.container)
                }
                guard let directory = self?.downloadsDirectory else { return }
                let fileName = "\(stem).\(ext)"
                let bytes = try await Self.streamToDisk(
                    request: URLRequest(url: url),
                    tempURL: tempDestination,
                    finalURL: directory.appendingPathComponent(fileName, isDirectory: false),
                    retagsHEVC: ext == "mp4" && converts
                ) { [weak self] progress in
                    Task { @MainActor [weak self] in
                        self?.updateStatus(for: key, to: .downloading(progress: progress))
                    }
                }
                Self.discard(conversion, context: context, server: server)
                guard !Task.isCancelled, let self else { return }
                self.activeTasks[taskID] = nil
                self.upsert(Entry(key: key, serverName: server.name, item: item, status: .completed(fileName: fileName, byteCount: bytes)))
                self.saveManifest()
            } catch {
                Self.discard(conversion, context: context, server: server)
                Self.removeFileIfPresent(tempDestination)
                // A cancelled request fails with its own error; the entry is already gone.
                guard !Task.isCancelled, let self else { return }
                let reason = (error as? PlexError)?.userFacingMessage ?? error.localizedDescription
                Self.log.error("Download failed for \(taskID, privacy: .public): \(reason, privacy: .public)")
                self.activeTasks[taskID] = nil
                let message = PlexError.sanitizeUserMessage(reason)
                self.upsert(Entry(key: key, serverName: server.name, item: item, status: .failed(message: "Download failed: \(message)")))
                self.saveManifest()
            }
        }
    }

    private static func waitUntilReady(
        _ copy: OfflineConversion,
        context: PlexContext,
        server: VerifiedServer,
        onProgress: @MainActor (Double) -> Void
    ) async throws {
        while true {
            switch try await copy.status(context, server) {
            case .ready:
                return
            case let .preparing(progress):
                onProgress(progress)
            case let .failed(reason):
                throw ConversionFailed(server: server.name, reason: reason)
            }
            try await Task.sleep(for: .seconds(1))
        }
    }

    private struct ConversionFailed: LocalizedError {
        let server: String
        let reason: String?
        var errorDescription: String? {
            "\(server) could not convert this file to one your device plays offline\(reason.map { " (\($0))" } ?? ""). It still streams; try the download again later."
        }
    }

    /// Outlives a cancelled download, so the server never keeps converting for nobody.
    private static func discard(_ copy: OfflineConversion?, context: PlexContext, server: VerifiedServer) {
        guard let copy else { return }
        Task {
            do throws(PlexError) {
                try await copy.discard(context, server)
            } catch {
                log.error("Could not remove a prepared copy: \(error.userFacingMessage, privacy: .public)")
            }
        }
    }

    public func cancelDownload(key: DownloadKey) {
        let taskID = key.storageID
        activeTasks[taskID]?.cancel()
        activeTasks[taskID] = nil
        let tempURL = downloadsDirectory.appendingPathComponent("\(key.fileStem).part", isDirectory: false)
        Self.removeFileIfPresent(tempURL)
        allEntries.removeAll { $0.key == key }
        saveManifest()
    }

    public func deleteDownload(key: DownloadKey) {
        let taskID = key.storageID
        activeTasks[taskID]?.cancel()
        activeTasks[taskID] = nil
        if let existing = allEntries.first(where: { $0.key == key }),
           case let .completed(fileName, _) = existing.status {
            let fileURL = downloadsDirectory.appendingPathComponent(fileName, isDirectory: false)
            Self.removeFileIfPresent(fileURL)
        }
        let tempURL = downloadsDirectory.appendingPathComponent("\(key.fileStem).part", isDirectory: false)
        Self.removeFileIfPresent(tempURL)
        allEntries.removeAll { $0.key == key }
        saveManifest()
    }

    public func cancelAllActiveDownloads() {
        for task in activeTasks.values {
            task.cancel()
        }
        activeTasks.removeAll()
    }

    // MARK: Offline Resume & Scrobble Persistence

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
        context: PlexContext
    ) async -> [OfflineProgressFlushFailure] {
        let pending = pendingProgress(forProfile: profileUUID)
        guard !pending.isEmpty else { return [] }
        let snapshotsByKey = Dictionary(pending.map { ($0.key, $0.updatedAt) }, uniquingKeysWith: { _, latest in latest })
        let result = await OfflinePlaybackProgress.flush(
            pending,
            profileUUID: profileUUID,
            servers: servers,
            context: context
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
        scrobbled: Bool
    ) {
        guard durationMs > 0 else { return }
        let clampedPosition = min(positionMs, durationMs)
        let existingScrobbled = pendingProgress.first(where: { $0.key == key })?.scrobbled ?? false
        let updated = OfflinePlaybackProgress(
            key: key,
            title: title,
            positionMs: clampedPosition,
            durationMs: durationMs,
            scrobbled: scrobbled || existingScrobbled,
            updatedAt: Date()
        )
        if let idx = pendingProgress.firstIndex(where: { $0.key == key }) {
            pendingProgress[idx] = updated
        } else {
            pendingProgress.append(updated)
        }
        savePendingProgress()
    }

    public func clearOfflineProgress(for key: DownloadKey) {
        pendingProgress.removeAll { $0.key == key }
        savePendingProgress()
    }

    // MARK: Manifest Persistence

    /// Moves a running download along. A late report never revives a finished or removed one.
    private func updateStatus(for key: DownloadKey, to status: Status) {
        guard let idx = allEntries.firstIndex(where: { $0.key == key }) else { return }
        switch allEntries[idx].status {
        case .preparing, .downloading: allEntries[idx].status = status
        case .completed, .failed: break
        }
    }

    private func upsert(_ entry: Entry) {
        if let idx = allEntries.firstIndex(where: { $0.key == entry.key }) {
            allEntries[idx] = entry
        } else {
            allEntries.insert(entry, at: 0)
        }
    }

    private func ensureDirectoryExists() {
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
            // Any in-flight download from a previous launch is no longer running.
            allEntries = decoded.compactMap { entry in
                switch entry.status {
                case let .completed(fileName, _):
                    let fileURL = downloadsDirectory.appendingPathComponent(fileName, isDirectory: false)
                    return FileManager.default.fileExists(atPath: fileURL.path) ? entry : nil
                case .preparing, .downloading:
                    return Entry(
                        key: entry.key,
                        serverName: entry.serverName,
                        item: entry.item,
                        status: .failed(message: "Download interrupted. Tap retry to resume."),
                        addedAt: entry.addedAt
                    )
                case .failed:
                    return entry
                }
            }
        } catch {
            // Pre-scoping manifests without profileUUID/serverMachineIdentifier are intentionally not loaded
            // so restricted profiles never inherit unscoped items.
            Self.log.error("Ignoring incompatible downloads manifest: \(error.localizedDescription, privacy: .public)")
            allEntries = []
        }
    }

    private func saveManifest() {
        do {
            ensureDirectoryExists()
            let data = try JSONEncoder().encode(allEntries)
            try data.write(to: manifestURL, options: .atomic)
        } catch {
            Self.log.error("Failed to save downloads manifest: \(error.localizedDescription, privacy: .public)")
        }
    }

    private func loadPendingProgress() {
        guard FileManager.default.fileExists(atPath: progressURL.path) else { return }
        do {
            let data = try Data(contentsOf: progressURL)
            pendingProgress = try JSONDecoder().decode([OfflinePlaybackProgress].self, from: data)
        } catch {
            Self.log.error("Failed to read offline playback progress: \(error.localizedDescription, privacy: .public)")
            pendingProgress = []
        }
    }

    private func savePendingProgress() {
        do {
            ensureDirectoryExists()
            let data = try JSONEncoder().encode(pendingProgress)
            try data.write(to: progressURL, options: .atomic)
        } catch {
            Self.log.error("Failed to save offline playback progress: \(error.localizedDescription, privacy: .public)")
        }
    }

    nonisolated private static func streamToDisk(
        request: URLRequest,
        tempURL: URL,
        finalURL: URL,
        retagsHEVC: Bool,
        onProgress: @escaping @Sendable (Double) -> Void
    ) async throws -> Int64 {
        let delegate = DownloadProgressDelegate(onProgress: onProgress)
        let (downloadedURL, response) = try await URLSessionHTTPTransport.guarded.download(for: request, delegate: delegate)
        guard let http = response as? HTTPURLResponse, (200..<300).contains(http.statusCode) else {
            removeFileIfPresent(downloadedURL)
            let status = (response as? HTTPURLResponse)?.statusCode ?? 0
            throw PlexError.httpStatus(operation: "Download media", url: request.url?.absoluteString ?? "", status: status)
        }
        try Task.checkCancellation()
        removeFileIfPresent(tempURL)
        removeFileIfPresent(finalURL)
        try FileManager.default.moveItem(at: downloadedURL, to: tempURL)
        if retagsHEVC { try OfflineConversion.retagHEVC(at: tempURL) }
        try FileManager.default.moveItem(at: tempURL, to: finalURL)
        let attrs = try FileManager.default.attributesOfItem(atPath: finalURL.path)
        let byteCount = (attrs[.size] as? NSNumber)?.int64Value ?? max(0, response.expectedContentLength)
        onProgress(1.0)
        return byteCount
    }

    nonisolated private static func removeFileIfPresent(_ url: URL) {
        if FileManager.default.fileExists(atPath: url.path) {
            do {
                try FileManager.default.removeItem(at: url)
            } catch {
                log.error("Failed to remove download file: \(error.localizedDescription, privacy: .public)")
            }
        }
    }

    private static func sanitizedExtension(_ container: String?) -> String {
        let raw = (container ?? "mp4").lowercased()
        let allowed = CharacterSet.alphanumerics
        let cleaned = String(raw.unicodeScalars.filter { allowed.contains($0) })
        return cleaned.isEmpty ? "mp4" : cleaned
    }
}

private final class DownloadProgressDelegate: NSObject, URLSessionDownloadDelegate, Sendable {
    let onProgress: @Sendable (Double) -> Void

    init(onProgress: @escaping @Sendable (Double) -> Void) {
        self.onProgress = onProgress
    }

    func urlSession(
        _ session: URLSession,
        task: URLSessionTask,
        willPerformHTTPRedirection response: HTTPURLResponse,
        newRequest request: URLRequest,
        completionHandler: @escaping @Sendable (URLRequest?) -> Void
    ) {
        completionHandler(nil)
    }

    func urlSession(
        _ session: URLSession,
        downloadTask: URLSessionDownloadTask,
        didWriteData bytesWritten: Int64,
        totalBytesWritten: Int64,
        totalBytesExpectedToWrite: Int64
    ) {
        guard totalBytesExpectedToWrite > 0 else { return }
        onProgress(min(1, Double(totalBytesWritten) / Double(totalBytesExpectedToWrite)))
    }

    func urlSession(
        _ session: URLSession,
        downloadTask: URLSessionDownloadTask,
        didFinishDownloadingTo location: URL
    ) {}
}
#endif
