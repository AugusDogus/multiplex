import Foundation

/// One labelled value on a details page or in Get Info.
public struct MediaFact: Sendable, Hashable, Identifiable {
    public let label: String
    public let value: String
    public var id: String { label }

    public init(_ label: String, _ value: String) {
        self.label = label
        self.value = value
    }

    static func list(_ entries: [(String, String?)]) -> [MediaFact] {
        entries.compactMap { label, value in
            guard let value, !value.isEmpty else { return nil }
            return MediaFact(label, value)
        }
    }
}

/// What a movie, show, season or episode page says about its item.
extension MediaItem {
    /// `Movie`, `TV Show`, `Episode`: the item's kind in one badge or search result.
    public var typeLabel: String {
        switch type {
        case "movie": "Movie"
        case "show": "TV Show"
        case "season": "Season"
        case "episode": "Episode"
        case "artist": "Artist"
        case "album": "Album"
        case "track": "Track"
        case "photo": "Photo"
        case "photoalbum": "Photo Album"
        case "clip": "Video"
        case "person": "Person"
        case "collection": "Collection"
        case "channel": "Channel"
        default: type.capitalized
        }
    }

    /// The large title: episodes and seasons are headed by their show.
    public var detailTitle: String {
        let parent = switch type {
        case "episode": grandparentTitle
        case "season": parentTitle
        default: String?.none
        }
        guard let parent, !parent.isEmpty else { return title }
        return parent
    }

    /// The episode's or season's own title, under the show's, or who an album is by.
    public var detailSubtitle: String? {
        if type == "album" { return parentTitle }
        return detailTitle == title ? nil : title
    }

    public var directedBy: String? {
        let names = (directors ?? []).map(\.tag).filter { !$0.isEmpty }
        return names.isEmpty ? nil : "Directed by \(names.joined(separator: ", "))"
    }

    /// Year, runtime and rating; `2 seasons`, `5 episodes` for shows; `S1 · E1` last for episodes;
    /// `2 items` for collections.
    public var detailFacts: [String] {
        let facts: [String?] = switch type {
        case "show":
            [
                year.map(String.init),
                childCount.flatMap { MediaFormat.count($0, "season") },
                leafCount.flatMap { MediaFormat.count($0, "episode") },
                contentRating,
            ]
        case "season":
            [leafCount.flatMap { MediaFormat.count($0, "episode") }]
        case "collection":
            [childCount.map(MediaFormat.itemCount)]
        default:
            [year.map(String.init), runtimeLabel, contentRating, episodeCode]
        }
        return facts.compactMap { $0 }.filter { !$0.isEmpty }
    }

    /// `87%`: the audience score, else the critics'.
    public var ratingPercent: String? {
        guard let score = audienceRating ?? rating, score > 0 else { return nil }
        return "\((score <= 10 ? score * 10 : score).rounded().whole)%"
    }

    /// `45m left` while there is a resume point.
    public var timeLeft: String? {
        let place = Double(placeMs())
        guard place > 0, let duration, place < duration else { return nil }
        return MediaFormat.remaining(durationMs: duration, viewOffsetMs: place)
    }

    /// Poster art: the show's for an episode.
    public var posterPath: String? {
        switch type {
        case "episode": grandparentThumb ?? thumb
        case "season": thumb ?? parentThumb
        default: thumb
        }
    }

    /// Backdrop art, falling back to the poster so a page is never left with a bare header.
    public var backdropPath: String? {
        art ?? grandparentArt ?? posterPath
    }

    /// `2010`, or `Orbital · S1 · E1` for an episode, whose own title stands above it, then the length unless
    /// that stands apart, and how much is left.
    public func playlistLine(withLength: Bool) -> String {
        let own = type == "episode" ? [grandparentTitle, episodeCode] : [year.map(String.init)]
        return (own + [withLength ? runtimeLabel : nil, timeLeft]).compactMap { $0 }.joined(separator: " · ")
    }

    /// `2010 · 98.2 MB` under a download, or `S1 · E1 · 98.2 MB`.
    public func downloadLine(byteCount: Int64) -> String {
        let size = ByteCountFormatter.string(fromByteCount: byteCount, countStyle: .file)
        return [episodeCode ?? year.map(String.init), size].compactMap { $0 }.joined(separator: " · ")
    }

    /// `Episode 1 · 2m`, under an episode in its season's list.
    public var episodeListLabel: String {
        [index.map { "Episode \($0)" }, runtimeLabel].compactMap { $0 }.joined(separator: " · ")
    }

    /// Share of a show's or season's episodes that are watched, once any is.
    public var watchedFraction: Double? {
        guard let leafCount, leafCount > 0, let viewedLeafCount, viewedLeafCount > 0 else { return nil }
        return min(1, Double(viewedLeafCount) / Double(leafCount))
    }

    /// The Video, Audio and Subtitles strip.
    public var technicalFacts: [MediaFact] {
        guard let media = media?.first else { return [] }
        let video = streams.first { $0.kind == .video }
        let resolution = (media.videoResolution ?? (video?.height ?? media.height).map(String.init)).map(MediaFormat.resolution)
        let codec = (video?.codec ?? media.videoCodec).map(MediaFormat.codec)
        let videoLabel: String? = switch (resolution, codec) {
        case let (resolution?, codec?): "\(resolution) (\(codec))"
        case let (resolution?, nil): resolution
        case let (nil, codec): codec
        }
        let subtitle = subtitleStreams.first(where: \.selected) ?? subtitleStreams.first
        return MediaFact.list([
            ("Video", videoLabel),
            ("Audio", MediaStream.effectiveAudio(in: streams)?.label),
            ("Subtitles", subtitle?.label),
        ])
    }

    /// Everything Get Info lists: each version of the item, its files and their streams.
    public var versions: [MediaVersion] {
        let all = media ?? []
        return all.enumerated().map { offset, media in
            MediaVersion(id: offset, label: all.count > 1 ? "Version \(offset + 1)" : "Media", media: media)
        }
    }

    /// Type, episode, year, rating and runtime, as short chips over Continue Watching options.
    public var detailChips: [String] {
        [typeLabel, episodeCode, year.map(String.init), contentRating, runtimeLabel].compactMap { $0 }
    }

    /// `Watched today`, `Watched yesterday`, `Watched 3 days ago`, then the date; a song is `Played`.
    public func lastWatchedLabel(now: Date = Date(), locale: Locale = .current) -> String? {
        guard let lastViewedAt, lastViewedAt > 0 else { return nil }
        let watched = Date(timeIntervalSince1970: TimeInterval(lastViewedAt))
        let days = Int((now.timeIntervalSince(watched) / 86_400).rounded(.down))
        let verb = type == "track" ? "Played" : "Watched"
        switch days {
        case ..<1: return "\(verb) today"
        case 1: return "\(verb) yesterday"
        case 2..<7: return "\(verb) \(days) days ago"
        default:
            let formatter = DateFormatter()
            formatter.locale = locale
            formatter.setLocalizedDateFormatFromTemplate("MMMd")
            return "\(verb) \(formatter.string(from: watched))"
        }
    }
}

/// One version (`Media`) of an item in Get Info.
public struct MediaVersion: Sendable, Hashable, Identifiable {
    public struct File: Sendable, Hashable, Identifiable {
        public let id: Int
        public let path: String?
        public let facts: [MediaFact]
        public let streams: [Track]

        /// The tracks of one kind together, which fold into a line each.
        public var groups: [TrackGroup] {
            TrackGroup.Kind.allCases.compactMap { kind in
                let tracks = streams.filter { $0.group == kind }
                return tracks.isEmpty ? nil : TrackGroup(kind: kind, tracks: tracks)
            }
        }
    }

    public struct TrackGroup: Sendable, Hashable, Identifiable {
        public enum Kind: String, Sendable, CaseIterable {
            case video = "Video", audio = "Audio", subtitles = "Subtitles"
        }

        public let kind: Kind
        public let tracks: [Track]
        public var id: Kind { kind }
        /// A file has one picture, and as many others as somebody put in.
        public var folds: Bool { kind != .video }

        /// `English, Japanese`, and `34 languages` once naming them fills more than a line.
        public var summary: String {
            var languages: [String] = []
            for language in tracks.compactMap(\.language) where !languages.contains(language) { languages.append(language) }
            switch languages.count {
            case 0: return MediaFormat.count(tracks.count, "track") ?? ""
            case 1, 2: return languages.joined(separator: ", ")
            default: return "\(languages.count) languages"
            }
        }
    }

    public struct Track: Sendable, Hashable, Identifiable {
        public let id: Int
        /// `Video`, `Audio` or `Subtitle`.
        public let kind: String
        public let title: String
        public let facts: [MediaFact]
        let group: TrackGroup.Kind
        let language: String?
    }

    public let id: Int
    public let label: String
    public let facts: [MediaFact]
    public let files: [File]

    init(id: Int, label: String, media: MediaInfo) {
        self.id = id
        self.label = label
        let size = MediaFormat.dimensions(media.width, media.height)
        facts = MediaFact.list([
            ("Container", media.container?.uppercased()),
            ("Resolution", media.videoResolution.map(MediaFormat.resolution).map { name in size.map { "\(name) (\($0))" } ?? name } ?? size),
            ("Video codec", media.videoCodec.map(MediaFormat.codec)),
            ("Frame rate", media.videoFrameRate),
            ("Bitrate", MediaFormat.bitrate(kbps: media.bitrate)),
            ("Audio codec", media.audioCodec.map(MediaFormat.codec)),
            ("Audio channels", media.audioChannels.map(String.init)),
        ])
        files = media.parts.enumerated().map { offset, part in
            File(
                id: offset,
                path: part.file,
                facts: MediaFact.list([
                    ("Size", MediaFormat.fileSize(bytes: part.size)),
                    ("Duration", MediaFormat.duration(ms: part.duration)),
                ]),
                streams: (part.streams ?? []).compactMap(Track.init)
            )
        }
    }
}

extension MediaVersion.Track {
    init?(_ stream: MediaStream) {
        let kind: String
        let facts: [(String, String?)]
        let group: MediaVersion.TrackGroup.Kind
        switch stream.kind {
        case .video:
            (kind, group) = ("Video", .video)
            facts = [
                ("Codec", stream.codec.map(MediaFormat.codec)),
                ("Resolution", MediaFormat.dimensions(stream.width, stream.height)),
                ("Bit depth", stream.bitDepth.map { "\($0)-bit" }),
                ("Frame rate", stream.frameRate.map { "\(MediaFormat.trimmed($0)) fps" }),
                ("Profile", stream.profile),
                ("Bitrate", MediaFormat.bitrate(kbps: stream.bitrate)),
            ]
        case .audio:
            (kind, group) = ("Audio", .audio)
            facts = [
                ("Codec", stream.codec.map(MediaFormat.codec)),
                ("Channels", stream.audioChannelLayout ?? stream.channels.map(String.init)),
                ("Language", stream.language),
                ("Bitrate", MediaFormat.bitrate(kbps: stream.bitrate)),
                ("Selected", stream.selected ? "Yes" : nil),
                ("Default", stream.isDefault ? "Yes" : nil),
            ]
        case .subtitle:
            (kind, group) = ("Subtitle", .subtitles)
            facts = [
                ("Codec", stream.codec.map(MediaFormat.codec)),
                ("Language", stream.language),
                ("SDH", stream.isSDH ? "Yes" : nil),
                ("Forced", stream.forced ? "Yes" : nil),
                ("Selected", stream.selected ? "Yes" : nil),
            ]
        case .other:
            return nil
        }
        self.init(id: stream.id, kind: kind, title: stream.label, facts: MediaFact.list(facts), group: group, language: stream.language)
    }
}

extension MediaFormat {
    /// `1 season`, `5 episodes`; `nil` for zero.
    public static func count(_ count: Int, _ noun: String) -> String? {
        guard count > 0 else { return nil }
        return "\(count) \(noun)\(count == 1 ? "" : "s")"
    }

    /// `H.264`, `HEVC`, `AC3`.
    public static func codec(_ codec: String) -> String {
        codec.lowercased() == "h264" ? "H.264" : codec.uppercased()
    }

    /// `8.0 Mbps`, `640 kbps`.
    public static func bitrate(kbps: Double?) -> String? {
        guard let kbps, kbps > 0 else { return nil }
        return kbps >= 1000 ? "\(oneDecimal(kbps / 1000)) Mbps" : "\(kbps.rounded().whole) kbps"
    }

    /// `3.9 GB`, `812 MB`, in binary units like Plex.
    public static func fileSize(bytes: Double?) -> String? {
        guard var value = bytes, value > 0 else { return nil }
        let units = ["B", "KB", "MB", "GB", "TB"]
        var unit = 0
        while value >= 1024, unit < units.count - 1 {
            value /= 1024
            unit += 1
        }
        return "\(unit == 0 || value >= 100 ? String(value.rounded().whole) : oneDecimal(value)) \(units[unit])"
    }

    /// Plex's `1080`, `4k` and `sd` as people write them: 1080p, 4K, SD.
    static func resolution(_ plex: String) -> String { plex.allSatisfy(\.isNumber) ? "\(plex)p" : plex.uppercased() }

    /// `1920×1080`.
    public static func dimensions(_ width: Int?, _ height: Int?) -> String? {
        guard let width, let height, width > 0, height > 0 else { return nil }
        return "\(width)×\(height)"
    }

    /// `AR` for Ana Reyes.
    public static func initials(_ name: String) -> String {
        name.split(separator: " ").prefix(2).compactMap(\.first).map { $0.uppercased() }.joined()
    }

    /// `24` or `23.976`, without trailing zeros.
    static func trimmed(_ value: Double) -> String {
        value.rounded() == value ? String(value.whole) : String((value * 1000).rounded() / 1000)
    }

    private static func oneDecimal(_ value: Double) -> String {
        String((value * 10).rounded() / 10)
    }
}

/// Which episode Play starts on a show or season page.
public enum NextEpisode {
    /// The one being watched (most recent first), else the first unwatched, else the first.
    public static func pick(from episodes: [MediaItem]) -> MediaItem? {
        let playable = episodes.filter { $0.playable == .video }
        let started = playable.filter { ($0.viewOffset ?? 0) > 0 }
        return started.max { ($0.lastViewedAt ?? 0) < ($1.lastViewedAt ?? 0) }
            ?? playable.first { !$0.isWatched }
            ?? playable.first
    }

    /// The order seasons are watched in: by number, with Specials (season 0) last.
    public static func ordered(_ seasons: [MediaItem]) -> [MediaItem] {
        func rank(_ season: MediaItem) -> Int {
            guard let index = season.index else { return 1 }
            return index == 0 ? Int.max : index
        }
        return seasons.filter { $0.type == "season" }.sorted { rank($0) < rank($1) }
    }

    /// An episode to play and the season it plays on through.
    public struct Target: Sendable, Equatable {
        public let episode: MediaItem
        public let season: [MediaItem]

        public init(episode: MediaItem, season: [MediaItem]) {
            self.episode = episode
            self.season = season
        }
    }

    /// Play's target for a show: from the first season that is not fully watched, falling back to
    /// the first episode once everything is. Seasons load one at a time and stop at the first hit.
    public static func target(
        inShowSeasons seasons: [MediaItem],
        episodes load: @Sendable (MediaItem) async throws(PlexError) -> [MediaItem]
    ) async throws(PlexError) -> Target? {
        let ordered = ordered(seasons)
        var first: Target?
        for season in ordered {
            // Already known to be finished: only worth loading as the fallback.
            if season.isWatched, first != nil { continue }
            let episodes = try await load(season)
            guard let pick = pick(from: episodes) else { continue }
            if !pick.isWatched { return Target(episode: pick, season: episodes) }
            if first == nil { first = Target(episode: pick, season: episodes) }
        }
        return first
    }
}
