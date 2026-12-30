import Foundation

/// What a playback backend can decode without server help.
public struct DecoderProfile: Sendable, Equatable {
    public let containers: Set<String>
    public let videoCodecs: Set<String>
    public let audioCodecs: Set<String>
    public let maxWidth: Int
    public let maxHeight: Int
    /// Whether the display takes HDR. AVPlayer refuses an HDR stream outright when it does not.
    public let playsHDR: Bool

    public init(containers: Set<String>, videoCodecs: Set<String>, audioCodecs: Set<String>, maxWidth: Int, maxHeight: Int, playsHDR: Bool = true) {
        self.containers = containers
        self.videoCodecs = videoCodecs
        self.audioCodecs = audioCodecs
        self.maxWidth = maxWidth
        self.maxHeight = maxHeight
        self.playsHDR = playsHDR
    }

    /// Returns whether `codec` can be decoded natively by this profile
    /// (including `pcm_*` variants when `"pcm"` is supported).
    public func supportsAudioCodec(_ codec: String) -> Bool {
        let normalized = codec.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        guard !normalized.isEmpty else { return true }
        if audioCodecs.contains(normalized) { return true }
        if audioCodecs.contains("pcm"), normalized.hasPrefix("pcm") { return true }
        return false
    }

    /// AVFoundation + VideoToolbox.
    public static let avFoundation = avFoundation(playsHDR: true)

    public static func avFoundation(playsHDR: Bool) -> DecoderProfile { DecoderProfile(
        containers: ["mp4", "mov", "m4v", "m4a", "mp3", "aac", "flac", "wav"],
        videoCodecs: ["h264", "hevc", "av1"],
        audioCodecs: ["aac", "ac3", "eac3", "alac", "mp3", "flac", "pcm"],
        maxWidth: 3840,
        maxHeight: 2160,
        playsHDR: playsHDR
    ) }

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

/// What a playback engine is doing.
public enum PlaybackStatus: Sendable, Equatable {
    case idle
    case loading
    case playing
    case paused
    case ended
    case failed(Problem)

    /// The status once the viewer seeks. An engine that reached the end reports nothing more by
    /// itself, so seeking is what makes the video one that can play and pause again.
    public var afterSeek: PlaybackStatus { self == .ended ? .paused : self }
}

extension PlaybackStatus {
    /// Whether it stopped for good. The player's clock then says nothing about where the viewer was.
    public var isFailed: Bool {
        if case .failed = self { true } else { false }
    }

    /// Whether the play button pauses. A video that stalled still counts as playing: it carries on
    /// by itself once it has data. One loaded paused does not, which only `wantsToPlay` tells apart.
    public func isUnderWay(wantsToPlay: Bool) -> Bool {
        self == .playing || (self == .loading && wantsToPlay)
    }
}

extension Problem {
    /// Why a video that was open stopped, from what the player says of it. Losing the server is told
    /// apart from a video this device cannot go on with: a lower quality only helps with the second.
    public static func stopped(by cause: (any Error)?) -> Problem {
        let details = cause?.localizedDescription ?? "the stream ended early"
        guard let cause, isLostConnection(cause as NSError) else {
            return Problem("This device cannot play this file. Your server can convert it to a lower quality.", details: details)
        }
        return Problem("Playback stopped because the server no longer answers.", details: details)
    }

    /// Players wrap the network's own error in one of theirs.
    private static func isLostConnection(_ error: NSError) -> Bool {
        if error.domain == NSURLErrorDomain, lostConnectionCodes.contains(error.code) { return true }
        return (error.userInfo[NSUnderlyingErrorKey] as? NSError).map(isLostConnection) ?? false
    }

    private static let lostConnectionCodes: Set<Int> = [
        NSURLErrorTimedOut, NSURLErrorCannotFindHost, NSURLErrorCannotConnectToHost, NSURLErrorNetworkConnectionLost,
        NSURLErrorDNSLookupFailed, NSURLErrorNotConnectedToInternet, NSURLErrorDataNotAllowed, NSURLErrorResourceUnavailable,
    ]
}

/// Notices a server that takes requests and never answers. A player waits for one without end.
public struct Starvation: Sendable {
    /// Longer than a server takes to start converting a video.
    public static let silence = Duration.seconds(30)
    /// A Plex server ends every file it is sending to an account when something the account played has
    /// stopped. The player asks for the rest only once its own half minute is over.
    public static let cutFile = Duration.seconds(5)
    /// How long until somebody looks whether the server is still there.
    public static let doubt = Duration.seconds(8)

    private let patience: Duration
    private var last: (bufferedMs: UInt64?, at: ContinuousClock.Instant)?

    public init(patience: Duration = silence) { self.patience = patience }

    /// Whether a player that waits for data has had none for too long. `bufferedMs` is where its buffer ends.
    public mutating func isStarved(isWaiting: Bool, bufferedMs: UInt64?, at now: ContinuousClock.Instant = .now) -> Bool {
        guard isWaiting else {
            last = nil
            return false
        }
        if let last, last.bufferedMs == bufferedMs { return now - last.at >= patience }
        last = (bufferedMs, now)
        return false
    }
}

/// A stream that no longer plays, and where the viewer was in it.
public struct StreamLoss: Sendable, Equatable {
    public enum Kind: Sendable, Equatable {
        /// It played, and broke off.
        case brokeOff
        /// It did not open. A server that answers and sends such a stream has nothing better to send.
        case neverOpened
        /// Nothing has come for a while. The server may only be slow.
        case silent
        /// It ended well before the title does.
        case endedEarly
    }

    public let kind: Kind
    public let snapshot: LivePlaybackSnapshot
    /// What to say when it is not coming back.
    public let failure: Problem

    public init(_ kind: Kind, at snapshot: LivePlaybackSnapshot, failure: Problem = .stopped(by: nil)) {
        self.kind = kind
        self.snapshot = snapshot
        self.failure = failure
    }
}

/// Decides what becomes of a stream that broke off. A server that is away is waited for, and one that
/// answers but sends nothing that plays is not asked forever.
public struct StreamRecovery: Sendable {
    public enum Step: Sendable, Equatable {
        case reopen(after: Duration)
        /// Ask the server again after this long.
        case wait(Duration)
        /// The server is only slow, and its stream still comes.
        case carryOn
        case giveUp
    }

    /// After this long nobody may be there any more, and the title would start in an empty room.
    static let patience = Duration.seconds(600)
    static let pause = Duration.seconds(3)
    /// A stream that plays this long after it was opened again is a new one.
    static let settled = Duration.seconds(30)

    private var title: String?
    private var lostAt = ContinuousClock.now
    private var reopenedAt: ContinuousClock.Instant?
    private var reopenings = 0
    private var wasAway = false

    public init() {}

    /// The stream of `title` was lost at `now`.
    public mutating func lost(_ title: String, at now: ContinuousClock.Instant = .now) {
        if title == self.title, let reopenedAt, now - reopenedAt < Self.settled { return }
        self = StreamRecovery()
        self.title = title
        lostAt = now
    }

    /// What to do now that the server was asked whether it is there.
    public mutating func next(_ kind: StreamLoss.Kind, answers: Bool, at now: ContinuousClock.Instant = .now) -> Step {
        guard answers else {
            wasAway = true
            return now - lostAt < Self.patience ? .wait(Self.pause) : .giveUp
        }
        if !wasAway, kind == .silent { return .carryOn }
        // One that was away may need a few tries until it can make a stream again.
        guard reopenings < (wasAway ? 4 : kind == .neverOpened ? 0 : 1) else { return .giveUp }
        defer {
            reopenings += 1
            reopenedAt = now
        }
        return .reopen(after: Self.pause * reopenings)
    }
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
        case .p1080: "1080p · 12 Mbps"
        case .p720: "720p · 4 Mbps"
        case .p480: "480p · 1.5 Mbps"
        }
    }

    /// The next one down; `nil` at the lowest.
    public var lower: PlaybackQuality? {
        let all = Self.allCases
        guard let index = all.firstIndex(of: self), index + 1 < all.count else { return nil }
        return all[index + 1]
    }

    public var shortLabel: String {
        switch self {
        case .original: "Original"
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

/// How PMS should deliver subtitles during an HLS transcode.
public enum SubtitleDeliveryMode: String, Sendable, Equatable, Hashable {
    /// Burn subtitles into the transcoded video frames (`subtitles=burn`).
    case burn
}

/// How a client plays an item. Each case carries exactly what its player needs.
public enum PlaybackIntent: Sendable, Equatable {
    case direct(url: URL, media: PlaybackMedia, container: String)
    case hls(url: URL, media: PlaybackMedia, live: Bool, startSeconds: Double)
    case image(url: URL)

    /// Returns the PMS universal transcode `session` identifier when this intent uses `/transcode/universal/start.m3u8`.
    public var transcodeSessionID: String? {
        guard case let .hls(url, _, _, _) = self,
              url.path.contains("/transcode/universal/start.m3u8"),
              let items = URLComponents(url: url, resolvingAgainstBaseURL: false)?.queryItems,
              let session = items.first(where: { $0.name == "session" })?.value,
              !session.isEmpty
        else { return nil }
        return session
    }

    /// Whether the server may send the video of a film or an episode as it is, in pieces that its playlist does not describe well.
    public var mayCopyVideo: Bool {
        guard transcodeSessionID != nil, case let .hls(url, .video, live: false, _) = self else { return false }
        return URLComponents(url: url, resolvingAgainstBaseURL: false)?.queryItems?.contains { $0.name == "directStream" && $0.value == "1" } ?? false
    }

    /// The decision to request right before opening this intent's transcode, or nil when it opens none.
    /// PMS answers the stream with HTTP 400 without one, and counts it only for the session it names.
    public var transcodeDecisionURL: URL? {
        guard transcodeSessionID != nil, case let .hls(url, _, _, _) = self,
              var parts = URLComponents(url: url, resolvingAgainstBaseURL: false)
        else { return nil }
        parts.percentEncodedPath = parts.percentEncodedPath
            .replacingOccurrences(of: "/universal/start.m3u8", with: "/universal/decision")
        return parts.url
    }
}

public enum PlaybackPlanner {
    /// What converted music has to be. PMS knows no such format by itself, and without one it refuses
    /// to convert at all.
    private static let musicProfile = "add-transcode-target(type=musicProfile&context=streaming&protocol=hls&container=mpegts&audioCodec=aac)"

    /// Universal transcode. `waitForSegments=1` makes PMS hold the playlist until the first
    /// segments exist, so the player never stalls on an empty manifest.
    /// `offsetSeconds` is where PMS begins to prepare the stream. The playlist still covers the whole
    /// title on the same clock, so positions stay absolute and the player seeks there itself.
    /// Attaches a fresh `session` UUID.
    public static func transcodeURL(
        identity: ClientIdentity,
        server: VerifiedServer,
        item: MediaItem,
        media: PlaybackMedia,
        decoder: DecoderProfile = .avFoundation,
        offsetSeconds: Double = 0,
        quality: PlaybackQuality = .original,
        burnSubtitles: Bool = false,
        subtitleMode: SubtitleDeliveryMode? = nil,
        selectedAudio: MediaStream? = nil,
        forceHLSAudioRemux: Bool = false,
        forceTranscode: Bool = false,
        session: String = UUID().uuidString,
        tuned: String? = nil
    ) throws(PlexError) -> URL {
        let effectiveSubtitleMode: SubtitleDeliveryMode? = subtitleMode ?? (burnSubtitles ? .burn : nil)
        let path = media == .video
            ? "/video/:/transcode/universal/start.m3u8"
            : "/music/:/transcode/universal/start.m3u8"
        // Only video-frame changes (quality downscale, subtitle burn-in, or explicit full transcode)
        // set `directStream=0`. Audio-only HLS remux keeps `directStream=1` so video is stream-copied.
        let mustTranscode = (media == .video && quality.forceTranscode)
            || effectiveSubtitleMode == .burn
            || forceTranscode
        // Emit `directStreamAudio=0` whenever audio must be transcoded (forced HLS audio remux or
        // effective audio codec unsupported by the active decoder), and `1` only when stream-copyable.
        let audioCodecUnsupported: Bool = if let found = item.firstPart,
                                             let audioCodec = effectiveAudioCodec(
                                                 selectedAudio: selectedAudio,
                                                 part: found.part,
                                                 media: found.media
                                             ) {
            !decoder.supportsAudioCodec(audioCodec)
        } else {
            false
        }
        let mustTranscodeAudio = forceHLSAudioRemux || audioCodecUnsupported
        var items: [(String, String)] = [
            ("path", item.key),
            ("protocol", "hls"),
            ("directPlay", "0"),
            ("directStream", mustTranscode ? "0" : "1"),
            ("directStreamAudio", mustTranscodeAudio ? "0" : "1"),
            ("offset", offsetSeconds > 0 ? String(offsetSeconds) : "0"),
            ("waitForSegments", "1"),
            ("session", session),
        ]
        // PMS serves no media for a tuned channel to an identifier it was not tuned with. A film gets none:
        // progress reports carry none, and PMS would not see that both are one viewing.
        if item.isTunedSession, let identifier = tuned {
            items.append(("X-Plex-Session-Identifier", identifier))
        }
        if media == .audio { items.append(("X-Plex-Client-Profile-Extra", musicProfile)) }
        if media == .video, let bitrate = quality.maxVideoBitrate {
            items.append(("maxVideoBitrate", String(bitrate)))
            items.append(("videoQuality", "100"))
            items.append(("autoAdjustQuality", "0"))
        }
        if media == .video, let resolution = quality.videoResolution {
            items.append(("videoResolution", resolution))
        }
        if media == .video {
            if effectiveSubtitleMode == .burn {
                items.append(("subtitles", SubtitleDeliveryMode.burn.rawValue))
                items.append(("subtitleSize", "100"))
            } else {
                items.append(("subtitles", "none"))
            }
        }
        if media == .video, !mustTranscode, let profile = videoCopyProfile(item: item, decoder: decoder) {
            items.append(("X-Plex-Client-Profile-Name", "Generic"))
            items.append(("X-Plex-Client-Profile-Extra", profile))
        }
        // Live PMS rejects X-Plex-Platform=macOS on universal transcodes with HTTP 400;
        // iOS and tvOS are accepted natively, while macOS uses the Web HLS profile.
        let transcodeIdentity = identity.platform == "macOS"
            ? ClientIdentity(
                clientIdentifier: identity.clientIdentifier,
                platform: "Web",
                device: identity.device,
                product: identity.product,
                version: identity.version
            )
            : identity
        items += sessionParams(identity: transcodeIdentity, server: server)
        return try PlexURL.make(server.uri, path: path, items: items, operation: "Build transcode URL for \(item.title)")
    }

    /// The client profile that lets PMS copy the item's video, or nil when it has to encode it.
    /// Without one PMS re-encodes HEVC, 4K and HDR to 1080p H.264, the most its platform profiles allow.
    /// An encode must not get this profile: it has no size limit, so PMS would encode at 4K.
    private static func videoCopyProfile(item: MediaItem, decoder: DecoderProfile) -> String? {
        guard item.playable == .video, let found = item.firstPart,
              let video = found.media.videoCodec?.lowercased(), decoder.videoCodecs.contains(video),
              (found.media.width ?? 0) <= decoder.maxWidth, (found.media.height ?? 0) <= decoder.maxHeight
        else { return nil }
        // What every Apple device decodes: H.264 up to 8-bit and HEVC up to 10-bit, both 4:2:0.
        let videoCodecs: String, maxBitDepth: Int, profiles: Set<String>
        switch video {
        case "h264":
            (videoCodecs, maxBitDepth, profiles) = ("h264", 8, ["baseline", "constrained baseline", "main", "high"])
        case "hevc":
            (videoCodecs, maxBitDepth, profiles) = ("h264,hevc", 10, ["main", "main 10"])
        default:
            return nil
        }
        // Library rows list no streams, so the bit depth is often known only from the profile's name.
        let stream = found.part.streams?.first { $0.kind == .video }
        if let bitDepth = stream?.bitDepth, bitDepth > maxBitDepth { return nil }
        if let profile = found.media.videoProfile ?? stream?.profile, !profiles.contains(profile.lowercased()) { return nil }
        // Dolby Vision profile 5 shows in the wrong colors once PMS repackages it as plain HEVC.
        if stream?.dolbyVisionProfile == 5 { return nil }
        // Rows without streams say only "main 10", which may be HDR.
        if !decoder.playsHDR, video == "hevc", stream.map(\.isHDR) ?? (found.media.videoProfile?.lowercased() != "main") { return nil }
        // PMS converts to the first audio codec and copies the others. Apple plays HEVC over HLS only in mp4.
        let audioCodecs = (["aac"] + ["ac3", "eac3"].filter(decoder.supportsAudioCodec)).joined(separator: ",")
        return "add-transcode-target(type=videoProfile&context=streaming&protocol=hls&container=mp4"
            + "&videoCodec=\(videoCodecs)&audioCodec=\(audioCodecs)&replace=true)"
    }

    /// Resolves the PMS subtitle delivery mode for a selected subtitle stream under the active
    /// quality, audio-remux, transcode, and native-track matching state.
    ///
    /// - Off (`nil`) or non-subtitle stream -> `nil` (`subtitles=none`).
    /// - External client-rendered sidecar text subtitle (`isSidecarTextSubtitle`) -> `nil` (`subtitles=none`).
    /// - Bitmap/image subtitle (PGS, VobSub, DVB) -> `.burn` regardless of quality.
    /// - Embedded text subtitle (`mov_text`, `srt`, `ass`, etc.):
    ///   - `.burn` whenever video goes through an HLS transcode (`quality.forceTranscode`,
    ///     `forceHLSAudioRemux`, or `forceTranscode`) so PMS does not drop active captions.
    ///   - `nil` when Direct Playing on `.original` and `nativeTrackMatched` is `true`.
    ///   - `.burn` when `!nativeTrackMatched`.
    public static func effectiveSubtitleMode(
        for subtitle: MediaStream?,
        quality: PlaybackQuality = .original,
        forceHLSAudioRemux: Bool = false,
        forceTranscode: Bool = false,
        nativeTrackMatched: Bool = true
    ) -> SubtitleDeliveryMode? {
        guard let subtitle, subtitle.kind == .subtitle else { return nil }
        if subtitle.isSidecarTextSubtitle { return nil }
        if subtitle.isImageSubtitle { return .burn }
        if quality.forceTranscode || forceHLSAudioRemux || forceTranscode {
            return .burn
        }
        return nativeTrackMatched ? nil : .burn
    }

    /// Whether this device would get the video of `item` as it is, if the server did not have to draw a
    /// subtitle into it.
    public static func encodesForSubtitle(
        _ item: MediaItem,
        decoder: DecoderProfile,
        quality: PlaybackQuality,
        isBurning: Bool,
        selectedAudio: MediaStream?,
        forceHLSAudioRemux: Bool
    ) -> Bool {
        guard isBurning, quality == .original, item.playable == .video, let (media, part) = item.firstPart else { return false }
        let container = (part.container ?? media.container ?? "").lowercased()
        let playsDirectly = !forceHLSAudioRemux
            && canDirectPlay(media: media, part: part, container: container, kind: .video, decoder: decoder, selectedAudio: selectedAudio)
        return playsDirectly || videoCopyProfile(item: item, decoder: decoder) != nil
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
        burnSubtitles: Bool = false,
        subtitleMode: SubtitleDeliveryMode? = nil,
        selectedAudio: MediaStream? = nil,
        selectedSubtitle: MediaStream? = nil,
        forceHLSAudioRemux: Bool = false,
        forceTranscode: Bool = false,
        transcodeSession: String = UUID().uuidString,
        tuned: String? = nil
    ) throws(PlexError) -> PlaybackIntent {
        guard let playable = item.playable, let found = item.firstPart else {
            throw .playbackUnsupported(ratingKey: item.ratingKey, title: item.title, reason: "your Plex server lists no file for it")
        }
        let media = found.media
        let part = found.part
        let op = "Plan playback for \(item.title)"
        let container = (part.container ?? media.container ?? "").lowercased()

        switch playable {
        case .image:
            return .image(url: try LibraryClient.imageURL(server, path: part.key, width: viewport.width, height: viewport.height))
        // A tuned channel's session streams only through the transcoder; its own playlist is a 404.
        // The tuner's audio (often AC-3) is always converted.
        case .live where item.isTunedSession:
            let url = try transcodeURL(
                identity: identity,
                server: server,
                item: item,
                media: .video,
                decoder: decoder,
                quality: quality,
                forceHLSAudioRemux: true,
                session: transcodeSession,
                tuned: tuned
            )
            return .hls(url: url, media: .video, live: true, startSeconds: 0)
        case .live:
            let url = try PlexURL.server(server.uri, key: part.key, items: sessionParams(identity: identity, server: server), operation: op)
            return .hls(url: url, media: .video, live: true, startSeconds: 0)
        case .video, .audio:
            let kind: PlaybackMedia = playable == .audio ? .audio : .video
            let offset = max(0, offsetSeconds)
            // mpv asks for the first piece wherever it is to start, so the server had better begin there too.
            let preparedFrom = decoder == .mpv ? 0 : offset
            let canDirect = canDirectPlay(
                media: media,
                part: part,
                container: container,
                kind: kind,
                decoder: decoder,
                selectedAudio: selectedAudio
            )
            let explicitSubtitleMode: SubtitleDeliveryMode? = kind == .video ? (subtitleMode ?? (burnSubtitles ? .burn : nil)) : nil
            let resolvedStreamSubtitleMode: SubtitleDeliveryMode? = if kind == .video, let selectedSubtitle {
                effectiveSubtitleMode(
                    for: selectedSubtitle,
                    quality: quality,
                    forceHLSAudioRemux: forceHLSAudioRemux,
                    forceTranscode: forceTranscode || (container != "m3u8" && !canDirect),
                    nativeTrackMatched: explicitSubtitleMode != .burn
                )
            } else {
                nil
            }
            let effectiveSubtitleMode = explicitSubtitleMode ?? resolvedStreamSubtitleMode
            let requiresHLS = forceHLSAudioRemux
                || forceTranscode
                || (kind == .video && (quality.forceTranscode || effectiveSubtitleMode != nil))
            if container == "m3u8", !requiresHLS {
                var items: [(String, String)] = [("offset", preparedFrom > 0 ? String(preparedFrom) : "0"), ("waitForSegments", "1")]
                items += sessionParams(identity: identity, server: server)
                let url = try PlexURL.server(server.uri, key: part.key, items: items, operation: op)
                return .hls(url: url, media: kind, live: false, startSeconds: offset)
            }
            if !requiresHLS, canDirect {
                let url = try PlexURL.server(server.uri, key: part.key, items: [("X-Plex-Token", server.accessToken)], operation: op)
                return .direct(url: url, media: kind, container: container)
            }
            let url = try transcodeURL(
                identity: identity,
                server: server,
                item: item,
                media: kind,
                decoder: decoder,
                offsetSeconds: preparedFrom,
                quality: quality,
                burnSubtitles: burnSubtitles,
                subtitleMode: effectiveSubtitleMode,
                selectedAudio: selectedAudio,
                forceHLSAudioRemux: forceHLSAudioRemux,
                forceTranscode: forceTranscode,
                session: transcodeSession
            )
            return .hls(url: url, media: kind, live: false, startSeconds: offset)
        }
    }

    /// Resolves the effective audio codec for a media part.
    /// Uses `selectedAudio.codec` when passed, otherwise `MediaStream.effectiveAudio(in: part.streams)?.codec`,
    /// falling back to aggregate `media.audioCodec` only when the part lists no audio streams.
    static func effectiveAudioCodec(
        selectedAudio: MediaStream?,
        part: MediaPart,
        media: MediaInfo
    ) -> String? {
        if let selectedAudio, selectedAudio.kind == .audio {
            return selectedAudio.codec
        }
        if let effective = MediaStream.effectiveAudio(in: part.streams ?? []) {
            return effective.codec
        }
        return media.audioCodec
    }

    static func canDirectPlay(
        media: MediaInfo,
        part: MediaPart,
        container: String,
        kind: PlaybackMedia,
        decoder: DecoderProfile,
        selectedAudio: MediaStream? = nil
    ) -> Bool {
        guard decoder.containers.contains(container) else { return false }
        if let audio = effectiveAudioCodec(selectedAudio: selectedAudio, part: part, media: media),
           !decoder.supportsAudioCodec(audio) {
            return false
        }
        guard kind == .video else { return true }
        guard let video = media.videoCodec?.lowercased(), decoder.videoCodecs.contains(video) else { return false }
        return (media.width ?? 0) <= decoder.maxWidth && (media.height ?? 0) <= decoder.maxHeight
    }

    static func sessionParams(identity: ClientIdentity, server: VerifiedServer) -> [(String, String)] {
        identity.headers.sorted { $0.key < $1.key }.map { ($0.key, $0.value) } + [("X-Plex-Token", server.accessToken)]
    }

    static func seconds(_ value: Double) -> String {
        value.rounded() == value ? String(value.whole) : String(value)
    }
}

public enum PlaybackSpeed {
    /// What a speed is called: `Normal`, `0.5×`, `2×`.
    public static func label(_ speed: Double) -> String {
        if speed == 1 { return "Normal" }
        return speed.rounded() == speed ? "\(Int(speed))×" : "\(speed)×"
    }
}
