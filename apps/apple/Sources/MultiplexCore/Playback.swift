import Foundation

/// What a playback backend can decode without server help.
public struct DecoderProfile: Sendable, Equatable {
    public let containers: Set<String>
    public let videoCodecs: Set<String>
    public let audioCodecs: Set<String>
    public let maxWidth: Int
    public let maxHeight: Int

    public init(containers: Set<String>, videoCodecs: Set<String>, audioCodecs: Set<String>, maxWidth: Int, maxHeight: Int) {
        self.containers = containers
        self.videoCodecs = videoCodecs
        self.audioCodecs = audioCodecs
        self.maxWidth = maxWidth
        self.maxHeight = maxHeight
    }

    /// AVFoundation + VideoToolbox.
    public static let avFoundation = DecoderProfile(
        containers: ["mp4", "mov", "m4v", "m4a", "mp3", "aac", "flac", "wav"],
        videoCodecs: ["h264", "hevc", "av1"],
        audioCodecs: ["aac", "ac3", "eac3", "alac", "mp3", "flac", "pcm"],
        maxWidth: 3840,
        maxHeight: 2160
    )

    /// libmpv + FFmpeg + VideoToolbox + libass.
    public static let mpv = DecoderProfile(
        containers: ["mp4", "mov", "m4v", "mkv", "webm", "avi", "ts", "m4a", "mp3", "aac", "flac", "ogg", "wav"],
        videoCodecs: ["h264", "hevc", "av1", "vp9", "mpeg2video", "mpeg4", "vc1"],
        audioCodecs: ["aac", "ac3", "eac3", "alac", "mp3", "flac", "opus", "vorbis", "dca", "truehd", "pcm"],
        maxWidth: 3840,
        maxHeight: 2160
    )
}

public enum PlaybackMedia: Sendable, Equatable {
    case video
    case audio
}

/// Video quality selection for Direct Play vs server-side HLS transcode.
public enum PlaybackQuality: String, Sendable, Equatable, Hashable, CaseIterable, Identifiable {
    case original
    case p1080
    case p720
    case p480

    public var id: String { rawValue }

    public var label: String {
        switch self {
        case .original: "Original"
        case .p1080: "1080p (12 Mbps)"
        case .p720: "720p (4 Mbps)"
        case .p480: "480p (1.5 Mbps)"
        }
    }

    public var shortLabel: String {
        switch self {
        case .original: "Auto"
        case .p1080: "1080p"
        case .p720: "720p"
        case .p480: "480p"
        }
    }

    /// Maximum video bitrate in kbps, or `nil` for Original quality.
    public var maxVideoBitrate: Int? {
        switch self {
        case .original: nil
        case .p1080: 12_000
        case .p720: 4_000
        case .p480: 1_500
        }
    }

    /// Target video resolution (`WxH`), or `nil` for Original quality.
    public var videoResolution: String? {
        switch self {
        case .original: nil
        case .p1080: "1920x1080"
        case .p720: "1280x720"
        case .p480: "854x480"
        }
    }

    /// Non-original qualities always request server-side transcoding.
    public var forceTranscode: Bool { self != .original }
}

/// How a client plays an item. Each case carries exactly what its player needs.
public enum PlaybackIntent: Sendable, Equatable {
    case direct(url: URL, media: PlaybackMedia, container: String)
    case hls(url: URL, media: PlaybackMedia, live: Bool, startSeconds: Double)
    case image(url: URL)
}

public enum PlaybackPlanner {
    /// Universal transcode. `waitForSegments=1` makes PMS hold the playlist until the first
    /// segments exist, so the player never stalls on an empty manifest.
    /// Always emits `offset=0` so clients perform a single deterministic resume seek once
    /// `.readyToPlay`, preventing double-offset resume bugs.
    public static func transcodeURL(
        identity: ClientIdentity,
        server: VerifiedServer,
        item: MediaItem,
        media: PlaybackMedia,
        offsetSeconds: Double = 0,
        quality: PlaybackQuality = .original,
        burnSubtitles: Bool = false
    ) throws(PlexError) -> URL {
        _ = offsetSeconds
        let path = media == .video
            ? "/video/:/transcode/universal/start.m3u8"
            : "/music/:/transcode/universal/start.m3u8"
        let mustTranscode = (media == .video && quality.forceTranscode) || burnSubtitles
        var items: [(String, String)] = [
            ("path", item.key),
            ("protocol", "hls"),
            ("directPlay", "0"),
            ("directStream", mustTranscode ? "0" : "1"),
            ("offset", "0"),
            ("waitForSegments", "1"),
        ]
        if media == .video, let bitrate = quality.maxVideoBitrate {
            items.append(("maxVideoBitrate", String(bitrate)))
            items.append(("autoAdjustQuality", "0"))
        }
        if media == .video, let resolution = quality.videoResolution {
            items.append(("videoResolution", resolution))
        }
        if media == .video, burnSubtitles {
            items.append(("subtitles", "burn"))
        }
        items += sessionParams(identity: identity, server: server)
        return try PlexURL.make(server.uri, path: path, items: items, operation: "Build transcode URL for \(item.title)")
    }

    /// Decides direct play vs HLS (native or transcode) vs image for one item.
    public static func plan(
        identity: ClientIdentity,
        server: VerifiedServer,
        item: MediaItem,
        decoder: DecoderProfile,
        offsetSeconds: Double,
        viewport: (width: Int, height: Int),
        quality: PlaybackQuality = .original,
        burnSubtitles: Bool = false
    ) throws(PlexError) -> PlaybackIntent {
        guard let playable = item.playable, let found = item.firstPart else {
            throw .playbackUnsupported(ratingKey: item.ratingKey, title: item.title, reason: "it has no playable media part")
        }
        let media = found.media
        let part = found.part
        let op = "Plan playback for \(item.title)"
        let container = (part.container ?? media.container ?? "").lowercased()

        switch playable {
        case .image:
            return .image(url: try LibraryClient.imageURL(server, path: part.key, width: viewport.width, height: viewport.height))
        case .live:
            let url = try PlexURL.server(server.uri, key: part.key, items: sessionParams(identity: identity, server: server), operation: op)
            return .hls(url: url, media: .video, live: true, startSeconds: 0)
        case .video, .audio:
            let kind: PlaybackMedia = playable == .audio ? .audio : .video
            let offset = max(0, offsetSeconds)
            let forceTranscode = kind == .video && (quality.forceTranscode || burnSubtitles)
            if container == "m3u8", !forceTranscode {
                var items: [(String, String)] = [("offset", "0"), ("waitForSegments", "1")]
                items += sessionParams(identity: identity, server: server)
                let url = try PlexURL.server(server.uri, key: part.key, items: items, operation: op)
                return .hls(url: url, media: kind, live: false, startSeconds: offset)
            }
            if !forceTranscode, canDirectPlay(media: media, container: container, kind: kind, decoder: decoder) {
                let url = try PlexURL.server(server.uri, key: part.key, items: [("X-Plex-Token", server.accessToken)], operation: op)
                return .direct(url: url, media: kind, container: container)
            }
            let url = try transcodeURL(
                identity: identity,
                server: server,
                item: item,
                media: kind,
                offsetSeconds: 0,
                quality: quality,
                burnSubtitles: burnSubtitles
            )
            return .hls(url: url, media: kind, live: false, startSeconds: offset)
        }
    }

    static func canDirectPlay(media: MediaInfo, container: String, kind: PlaybackMedia, decoder: DecoderProfile) -> Bool {
        guard decoder.containers.contains(container) else { return false }
        if let audio = media.audioCodec?.lowercased(), !decoder.audioCodecs.contains(audio) { return false }
        guard kind == .video else { return true }
        guard let video = media.videoCodec?.lowercased(), decoder.videoCodecs.contains(video) else { return false }
        return (media.width ?? 0) <= decoder.maxWidth && (media.height ?? 0) <= decoder.maxHeight
    }

    static func sessionParams(identity: ClientIdentity, server: VerifiedServer) -> [(String, String)] {
        identity.headers.sorted { $0.key < $1.key }.map { ($0.key, $0.value) } + [("X-Plex-Token", server.accessToken)]
    }

    static func seconds(_ value: Double) -> String {
        value.rounded() == value ? String(Int(value)) : String(value)
    }
}
