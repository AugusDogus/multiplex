#if os(iOS) || os(tvOS)
import Foundation
import MultiplexCore
import Observation
import os

public enum DownloadStatus: Codable, Sendable, Equatable {
    case downloading(progress: Double)
    case completed(fileName: String, byteCount: Int64)
    case failed(message: String)
}

public struct DownloadEntry: Codable, Sendable, Equatable, Identifiable {
    public let id: String
    public let item: MediaItem
    public var status: DownloadStatus
    public let addedAt: Date

    public init(item: MediaItem, status: DownloadStatus, addedAt: Date = Date()) {
        self.id = item.ratingKey
        self.item = item
        self.status = status
        self.addedAt = addedAt
    }
}

/// Stores verified Plex media parts under `Application Support/Multiplex/Downloads/`
/// with streaming progress, cancellation, deletion, and offline playback lookup.
@MainActor
@Observable
public final class DownloadsManager {
    public typealias Status = DownloadStatus
    public typealias Entry = DownloadEntry

    public private(set) var entries: [Entry] = []

    @ObservationIgnored private var activeTasks: [String: Task<Void, Never>] = [:]
    @ObservationIgnored private let downloadsDirectory: URL
    @ObservationIgnored private let manifestURL: URL
    nonisolated private static let log = Logger(subsystem: "gg.multiplex", category: "DownloadsManager")

    public init() {
        let base = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask).first
            ?? FileManager.default.temporaryDirectory
        let dir = base
            .appendingPathComponent("Multiplex", isDirectory: true)
            .appendingPathComponent("Downloads", isDirectory: true)
        self.downloadsDirectory = dir
        self.manifestURL = dir.appendingPathComponent("manifest.json", isDirectory: false)
        ensureDirectoryExists()
        loadManifest()
    }

    public var completedEntries: [Entry] {
        entries.filter {
            if case .completed = $0.status { return true }
            return false
        }
    }

    public func entry(for ratingKey: String) -> Entry? {
        entries.first { $0.id == ratingKey }
    }

    public func isDownloaded(_ ratingKey: String) -> Bool {
        localFileURL(for: ratingKey) != nil
    }

    /// Returns the local `file://` URL when the download completed and still exists on disk.
    public func localFileURL(for ratingKey: String) -> URL? {
        guard let entry = entry(for: ratingKey),
              case let .completed(fileName, _) = entry.status
        else { return nil }
        let fileURL = downloadsDirectory.appendingPathComponent(fileName, isDirectory: false)
        guard FileManager.default.fileExists(atPath: fileURL.path) else { return nil }
        return fileURL
    }

    public func startDownload(_ item: MediaItem, server: VerifiedServer) {
        guard let found = item.firstPart else {
            upsert(Entry(item: item, status: .failed(message: "No downloadable media file was found.")))
            return
        }
        let ratingKey = item.ratingKey
        activeTasks[ratingKey]?.cancel()

        let url: URL
        do throws(PlexError) {
            url = try PlexURL.server(
                server.uri,
                key: found.part.key,
                items: [("X-Plex-Token", server.accessToken)],
                operation: "Download \(item.title)"
            )
        } catch {
            upsert(Entry(item: item, status: .failed(message: error.userFacingMessage)))
            return
        }

        let ext = Self.sanitizedExtension(found.part.container ?? found.media.container)
        let safeKey = Self.sanitizedFileStem(ratingKey)
        let fileName = "\(safeKey).\(ext)"
        let destination = downloadsDirectory.appendingPathComponent(fileName, isDirectory: false)
        let tempDestination = downloadsDirectory.appendingPathComponent("\(safeKey).part", isDirectory: false)

        ensureDirectoryExists()
        upsert(Entry(item: item, status: .downloading(progress: 0)))
        saveManifest()

        let request = URLRequest(url: url)
        activeTasks[ratingKey] = Task { [weak self] in
            do {
                let bytes = try await Self.streamToDisk(
                    request: request,
                    tempURL: tempDestination,
                    finalURL: destination
                ) { [weak self] progress in
                    Task { @MainActor [weak self] in
                        self?.updateProgress(for: ratingKey, progress: progress)
                    }
                }
                guard !Task.isCancelled, let self else { return }
                self.activeTasks[ratingKey] = nil
                self.upsert(Entry(item: item, status: .completed(fileName: fileName, byteCount: bytes)))
                self.saveManifest()
            } catch is CancellationError {
                Self.removeFileIfPresent(tempDestination)
                guard let self else { return }
                self.activeTasks[ratingKey] = nil
            } catch {
                Self.removeFileIfPresent(tempDestination)
                Self.log.error("Download failed for \(ratingKey, privacy: .public): \(error.localizedDescription, privacy: .public)")
                guard let self else { return }
                self.activeTasks[ratingKey] = nil
                let message = PlexError.sanitizeUserMessage(error.localizedDescription)
                self.upsert(Entry(item: item, status: .failed(message: "Download failed: \(message)")))
                self.saveManifest()
            }
        }
    }

    public func cancelDownload(ratingKey: String) {
        activeTasks[ratingKey]?.cancel()
        activeTasks[ratingKey] = nil
        let safeKey = Self.sanitizedFileStem(ratingKey)
        let tempURL = downloadsDirectory.appendingPathComponent("\(safeKey).part", isDirectory: false)
        Self.removeFileIfPresent(tempURL)
        entries.removeAll { $0.id == ratingKey }
        saveManifest()
    }

    public func deleteDownload(ratingKey: String) {
        activeTasks[ratingKey]?.cancel()
        activeTasks[ratingKey] = nil
        if let entry = entry(for: ratingKey), case let .completed(fileName, _) = entry.status {
            let fileURL = downloadsDirectory.appendingPathComponent(fileName, isDirectory: false)
            Self.removeFileIfPresent(fileURL)
        }
        let safeKey = Self.sanitizedFileStem(ratingKey)
        let tempURL = downloadsDirectory.appendingPathComponent("\(safeKey).part", isDirectory: false)
        Self.removeFileIfPresent(tempURL)
        entries.removeAll { $0.id == ratingKey }
        saveManifest()
    }

    private func updateProgress(for ratingKey: String, progress: Double) {
        guard let idx = entries.firstIndex(where: { $0.id == ratingKey }) else { return }
        if case .downloading = entries[idx].status {
            entries[idx].status = .downloading(progress: min(1, max(0, progress)))
        }
    }

    private func upsert(_ entry: Entry) {
        if let idx = entries.firstIndex(where: { $0.id == entry.id }) {
            entries[idx] = entry
        } else {
            entries.insert(entry, at: 0)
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
            entries = decoded.compactMap { entry in
                switch entry.status {
                case let .completed(fileName, _):
                    let fileURL = downloadsDirectory.appendingPathComponent(fileName, isDirectory: false)
                    return FileManager.default.fileExists(atPath: fileURL.path) ? entry : nil
                case .downloading:
                    return Entry(item: entry.item, status: .failed(message: "Download interrupted. Tap retry to resume."), addedAt: entry.addedAt)
                case .failed:
                    return entry
                }
            }
        } catch {
            Self.log.error("Failed to read downloads manifest: \(error.localizedDescription, privacy: .public)")
        }
    }

    private func saveManifest() {
        do {
            ensureDirectoryExists()
            let data = try JSONEncoder().encode(entries)
            try data.write(to: manifestURL, options: .atomic)
        } catch {
            Self.log.error("Failed to save downloads manifest: \(error.localizedDescription, privacy: .public)")
        }
    }

    nonisolated private static func streamToDisk(
        request: URLRequest,
        tempURL: URL,
        finalURL: URL,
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
        try FileManager.default.moveItem(at: downloadedURL, to: finalURL)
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

    private static func sanitizedFileStem(_ raw: String) -> String {
        let allowed = CharacterSet.alphanumerics.union(CharacterSet(charactersIn: "-_"))
        let cleaned = raw.unicodeScalars.map { allowed.contains($0) ? Character($0) : "_" }
        let stem = String(cleaned)
        return stem.isEmpty ? "media" : stem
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
        onProgress(Double(totalBytesWritten) / Double(totalBytesExpectedToWrite))
    }

    func urlSession(
        _ session: URLSession,
        downloadTask: URLSessionDownloadTask,
        didFinishDownloadingTo location: URL
    ) {}
}
#endif
