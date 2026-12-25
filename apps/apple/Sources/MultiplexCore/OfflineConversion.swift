import Foundation

/// A copy Plex repackages for offline playback, waiting in the server's download queue.
///
/// Originals are often Matroska or carry DTS, neither of which AVFoundation opens. The server copies
/// the video as it is into an MP4 (or music into an MP3), converting only audio it must. Text subtitles
/// come along; picture subtitles have no place in an MP4 and stay behind.
public struct OfflineConversion: Sendable, Equatable {
    public enum Status: Sendable, Equatable {
        /// 0...1.
        case preparing(progress: Double)
        case ready
        case failed(reason: String?)
    }

    let queue: Int
    let id: Int
    public let isAudio: Bool

    public var fileExtension: String { isAudio ? "mp3" : "mp4" }

    /// Whether the original file would not open in AVFoundation.
    public static func isNeeded(for item: MediaItem) -> Bool {
        guard let found = item.firstPart else { return false }
        let kind: PlaybackMedia = item.playable == .audio ? .audio : .video
        return !PlaybackPlanner.canDirectPlay(
            media: found.media,
            part: found.part,
            container: (found.part.container ?? found.media.container ?? "").lowercased(),
            kind: kind,
            decoder: .avFoundation
        )
    }

    private struct Queues: Decodable {
        struct Queue: Decodable { let id: Int }
        struct Container: Decodable { let DownloadQueue: [Queue]? }
        let MediaContainer: Container
    }

    private struct Added: Decodable {
        struct Entry: Decodable { let id: Int }
        struct Container: Decodable { let AddedQueueItems: [Entry]? }
        let MediaContainer: Container
    }

    private struct Items: Decodable {
        struct Transcode: Decodable { let progress: Double? }
        struct Entry: Decodable {
            let status: String
            let error: String?
            let TranscodeSession: Transcode?
        }
        struct Container: Decodable { let DownloadQueueItem: [Entry]? }
        let MediaContainer: Container
    }

    private static func profile(isAudio: Bool) -> String {
        isAudio
            ? "add-transcode-target(type=musicProfile&context=static&protocol=http&container=mp3&audioCodec=mp3&replace=true)"
            : "add-transcode-target(type=videoProfile&context=static&protocol=http&container=mp4&videoCodec=h264,hevc,av1&audioCodec=aac,ac3,eac3&subtitleCodec=mov_text&replace=true)"
    }

    /// Asks the server to prepare `item`.
    public static func start(_ ctx: PlexContext, _ server: VerifiedServer, item: MediaItem) async throws(PlexError) -> OfflineConversion {
        let op = "Prepare \(item.title) for offline playback"
        let isAudio = item.playable == .audio
        let queues = try await ctx.json(
            op, .post, url: try PlexURL.server(server.uri, key: "/downloadQueue", operation: op),
            as: Queues.self, token: server.accessToken
        )
        guard let queue = queues.MediaContainer.DownloadQueue?.first?.id else { throw refused(item) }
        let url = try PlexURL.server(server.uri, key: "/downloadQueue/\(queue)/add", items: [
            ("keys", item.key), ("protocol", "http"), ("context", "static"),
            ("directPlay", "0"), ("directStream", "1"), ("directStreamAudio", "1"),
            ("subtitles", "embedded"), ("advancedSubtitles", "text"),
            ("X-Plex-Client-Profile-Extra", profile(isAudio: isAudio)),
        ], operation: op)
        let added = try await ctx.json(op, .post, url: url, as: Added.self, token: server.accessToken)
        guard let id = added.MediaContainer.AddedQueueItems?.first?.id else { throw refused(item) }
        return OfflineConversion(queue: queue, id: id, isAudio: isAudio)
    }

    private static func refused(_ item: MediaItem) -> PlexError {
        .playbackUnsupported(ratingKey: item.ratingKey, title: item.title, reason: "the server did not accept it for conversion to a format this device plays offline")
    }

    public func status(_ ctx: PlexContext, _ server: VerifiedServer) async throws(PlexError) -> Status {
        let op = "Check the offline copy"
        let url = try PlexURL.server(server.uri, key: "/downloadQueue/\(queue)/items/\(id)", operation: op)
        let items = try await ctx.json(op, url: url, as: Items.self, token: server.accessToken)
        guard let entry = items.MediaContainer.DownloadQueueItem?.first else { return .failed(reason: nil) }
        switch entry.status {
        case "available": return .ready
        case "error", "expired": return .failed(reason: entry.error)
        default: return .preparing(progress: min(1, max(0, (entry.TranscodeSession?.progress ?? 0) / 100)))
        }
    }

    public enum Outcome: Sendable, Equatable {
        case ready
        case failed(reason: String?)
    }

    /// Waits for the server to finish the copy, which can take many minutes. A check that goes
    /// unanswered is made again, until none has been answered for `patience`.
    public func outcome(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        interval: Duration = .seconds(1),
        patience: Duration = .seconds(60),
        onProgress: @MainActor (Double) -> Void
    ) async throws(PlexError) -> Outcome {
        let clock = ContinuousClock()
        var unansweredSince: ContinuousClock.Instant?
        while true {
            do throws(PlexError) {
                switch try await status(ctx, server) {
                case .ready: return .ready
                case let .failed(reason): return .failed(reason: reason)
                case let .preparing(progress): await onProgress(progress)
                }
                unansweredSince = nil
            } catch where error.isTransient {
                let since = unansweredSince ?? clock.now
                guard clock.now - since < patience else { throw error }
                unansweredSince = since
            }
            do {
                try await clock.sleep(for: interval)
            } catch {
                throw .cancelled(operation: "Check the offline copy")
            }
        }
    }

    /// The finished file. The queue belongs to this device, so its identity travels with the request.
    public func fileURL(_ ctx: PlexContext, _ server: VerifiedServer) throws(PlexError) -> URL {
        try PlexURL.server(
            server.uri,
            key: "/downloadQueue/\(queue)/item/\(id)/media",
            items: PlaybackPlanner.sessionParams(identity: ctx.identity, server: server),
            operation: "Download the offline copy"
        )
    }

    /// Drops the prepared copy from the server, ending the conversion if it is still running.
    public func discard(_ ctx: PlexContext, _ server: VerifiedServer) async throws(PlexError) {
        let op = "Remove the prepared copy from the server"
        let url = try PlexURL.server(server.uri, key: "/downloadQueue/\(queue)/items/\(id)", operation: op)
        _ = try await ctx.send(op, .delete, url: url, token: server.accessToken)
    }

    /// Plex writes HEVC into MP4 as `hev1`, which AVFoundation refuses to open; the same stream opens as
    /// `hvc1`. Rewrites that four-byte tag in place and reports whether it found one.
    @discardableResult
    public static func retagHEVC(at url: URL) throws -> Bool {
        let file = try FileHandle(forUpdating: url)
        defer { try? file.close() }
        let end = try file.seekToEnd()
        return try retag(file, from: 0, to: end)
    }

    private static let parents: Set<String> = ["moov", "trak", "mdia", "minf", "stbl"]

    private static func retag(_ file: FileHandle, from start: UInt64, to end: UInt64) throws -> Bool {
        var found = false
        var offset = start
        while offset + 8 <= end {
            guard let box = try header(file, at: offset, end: end) else { return found }
            if parents.contains(box.type) {
                found = try retag(file, from: offset + box.header, to: offset + box.size) || found
            } else if box.type == "stsd" {
                // Version, flags and entry count come before the sample entries.
                var entry = offset + box.header + 8
                while entry + 8 <= offset + box.size, let sample = try header(file, at: entry, end: offset + box.size) {
                    if sample.type == "hev1" {
                        try file.seek(toOffset: entry + 4)
                        try file.write(contentsOf: Data("hvc1".utf8))
                        found = true
                    }
                    entry += sample.size
                }
            }
            offset += box.size
        }
        return found
    }

    private static func header(_ file: FileHandle, at offset: UInt64, end: UInt64) throws -> (type: String, size: UInt64, header: UInt64)? {
        try file.seek(toOffset: offset)
        guard let bytes = try file.read(upToCount: 16), bytes.count >= 8 else { return nil }
        let number = { (range: Range<Int>) in bytes[range].reduce(UInt64(0)) { $0 << 8 | UInt64($1) } }
        let type = String(decoding: bytes[4..<8], as: UTF8.self)
        var size = number(0..<4)
        var header: UInt64 = 8
        if size == 0 { size = end - offset }
        if size == 1 {
            guard bytes.count == 16 else { return nil }
            size = number(8..<16)
            header = 16
        }
        guard size >= header, size <= end - offset else { return nil }
        return (type, size, header)
    }
}
