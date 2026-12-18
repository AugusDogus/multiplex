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

/// How a client plays an item. Each case carries exactly what its player needs.
public enum PlaybackIntent: Sendable, Equatable {
    case direct(url: URL, media: PlaybackMedia, container: String)
    case hls(url: URL, media: PlaybackMedia, live: Bool, startSeconds: Double)
    case image(url: URL)
}

public enum PlaybackPlanner {
    /// Universal transcode. `waitForSegments=1` makes PMS hold the playlist until the first
    /// segments exist, so the player never stalls on an empty manifest.
    public static func transcodeURL(
        identity: ClientIdentity,
        server: VerifiedServer,
        item: MediaItem,
        media: PlaybackMedia,
        offsetSeconds: Double
    ) throws(PlexError) -> URL {
        let path = media == .video
            ? "/video/:/transcode/universal/start.m3u8"
            : "/music/:/transcode/universal/start.m3u8"
        var items: [(String, String)] = [
            ("path", item.key),
            ("protocol", "hls"),
            ("directStream", "1"),
            ("offset", seconds(offsetSeconds)),
            ("waitForSegments", "1"),
        ]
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
        viewport: (width: Int, height: Int)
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
            if container == "m3u8" {
                var items: [(String, String)] = [("offset", seconds(offset)), ("waitForSegments", "1")]
                items += sessionParams(identity: identity, server: server)
                let url = try PlexURL.server(server.uri, key: part.key, items: items, operation: op)
                return .hls(url: url, media: kind, live: false, startSeconds: offset)
            }
            if canDirectPlay(media: media, container: container, kind: kind, decoder: decoder) {
                let url = try PlexURL.server(server.uri, key: part.key, items: [("X-Plex-Token", server.accessToken)], operation: op)
                return .direct(url: url, media: kind, container: container)
            }
            let url = try transcodeURL(identity: identity, server: server, item: item, media: kind, offsetSeconds: offset)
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
