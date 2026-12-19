import Foundation

/// The five first-class Multiplex media kinds.
public enum MediaKind: String, Sendable, Hashable, CaseIterable, Codable {
    case movies
    case tv
    case liveTV
    case music
    case photos

    /// Plex section `type` to the kind it is presented as. Live TV comes from DVRs, not sections.
    public init?(sectionType: String) {
        switch sectionType {
        case "movie": self = .movies
        case "show": self = .tv
        case "artist": self = .music
        case "photo": self = .photos
        default: return nil
        }
    }

    public var label: String {
        switch self {
        case .movies: "Movies"
        case .tv: "TV Shows"
        case .liveTV: "Live TV"
        case .music: "Music"
        case .photos: "Photos"
        }
    }
}

public struct LibrarySection: Codable, Sendable, Equatable, Identifiable {
    public let key: String
    public let type: String
    public let title: String
    public var id: String { key }
}

/// One audio, video or subtitle stream on a `MediaPart`.
public struct MediaStream: Codable, Sendable, Hashable, Identifiable {
    public enum Kind: Sendable, Hashable {
        case video
        case audio
        case subtitle
        case other(Int)
    }

    public let id: Int
    public let streamType: Int
    public let key: String?
    public let codec: String?
    public let language: String?
    public let languageCode: String?
    public let displayTitle: String?
    public let extendedDisplayTitle: String?
    public let title: String?
    public let channels: Int?
    public let width: Int?
    public let height: Int?
    public let selected: Bool
    public let forced: Bool
    public let isDefault: Bool

    public var kind: Kind {
        switch streamType {
        case 1: .video
        case 2: .audio
        case 3: .subtitle
        default: .other(streamType)
        }
    }

    /// True when this subtitle stream is bitmap-based (PGS, VobSub, DVB) and needs burn-in on AVPlayer.
    public var isImageSubtitle: Bool {
        guard kind == .subtitle, let normalized = codec?.lowercased() else { return false }
        let bitmapCodecs: Set<String> = [
            "pgs", "hdmv_pgs_subtitle", "vobsub", "dvd_subtitle", "dvb_subtitle", "dvbsub", "xsub", "bitmap",
        ]
        return bitmapCodecs.contains(normalized)
    }

    /// True when this subtitle stream has an external Plex `key` and can be rendered client-side.
    public var isSidecarTextSubtitle: Bool {
        guard kind == .subtitle, let key, !key.isEmpty, !isImageSubtitle else { return false }
        return true
    }

    public var label: String {
        if let extendedDisplayTitle, !extendedDisplayTitle.isEmpty { return extendedDisplayTitle }
        if let displayTitle, !displayTitle.isEmpty { return displayTitle }
        var parts: [String] = []
        if let language, !language.isEmpty { parts.append(language) }
        if let title, !title.isEmpty, title != language { parts.append(title) }
        if let codec, !codec.isEmpty { parts.append(codec.uppercased()) }
        if forced { parts.append("Forced") }
        return parts.isEmpty ? "Track \(id)" : parts.joined(separator: " · ")
    }

    /// Disambiguates duplicate stream labels across a track list using
    /// `extendedDisplayTitle || displayTitle || language`, then codec/title/forced/index details.
    public static func disambiguatedLabels(for streams: [MediaStream]) -> [Int: String] {
        var counts: [String: Int] = [:]
        for stream in streams {
            counts[stream.label, default: 0] += 1
        }
        var seen: [String: Int] = [:]
        var result: [Int: String] = [:]
        for stream in streams {
            let base = stream.label
            guard (counts[base] ?? 0) > 1 else {
                result[stream.id] = base
                continue
            }
            var extras: [String] = []
            if let title = stream.title, !title.isEmpty, !base.localizedCaseInsensitiveContains(title) {
                extras.append(title)
            }
            if let codec = stream.codec, !codec.isEmpty, !base.localizedCaseInsensitiveContains(codec) {
                extras.append(codec.uppercased())
            }
            if let channels = stream.channels, stream.kind == .audio {
                let channelText = channels == 6 ? "5.1" : (channels == 8 ? "7.1" : "\(channels)ch")
                if !base.localizedCaseInsensitiveContains(channelText) {
                    extras.append(channelText)
                }
            }
            if stream.forced, !base.localizedCaseInsensitiveContains("forced") {
                extras.append("Forced")
            }
            if stream.key != nil, stream.kind == .subtitle, !base.localizedCaseInsensitiveContains("external") {
                extras.append("External")
            }
            let candidate = extras.isEmpty ? base : "\(base) (\(extras.joined(separator: ", ")))"
            let occurrence = (seen[candidate] ?? 0) + 1
            seen[candidate] = occurrence
            result[stream.id] = occurrence > 1 ? "\(candidate) #\(occurrence)" : candidate
        }
        return result
    }

    enum CodingKeys: String, CodingKey {
        case id, streamType, key, codec, language, languageCode, displayTitle, extendedDisplayTitle
        case title, channels, width, height, selected, forced
        case isDefault = "default"
    }

    public init(
        id: Int,
        streamType: Int,
        key: String? = nil,
        codec: String? = nil,
        language: String? = nil,
        languageCode: String? = nil,
        displayTitle: String? = nil,
        extendedDisplayTitle: String? = nil,
        title: String? = nil,
        channels: Int? = nil,
        width: Int? = nil,
        height: Int? = nil,
        selected: Bool = false,
        forced: Bool = false,
        isDefault: Bool = false
    ) {
        self.id = id
        self.streamType = streamType
        self.key = key
        self.codec = codec
        self.language = language
        self.languageCode = languageCode
        self.displayTitle = displayTitle
        self.extendedDisplayTitle = extendedDisplayTitle
        self.title = title
        self.channels = channels
        self.width = width
        self.height = height
        self.selected = selected
        self.forced = forced
        self.isDefault = isDefault
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        id = try c.decodeFlexibleInt(forKey: .id)
        streamType = try c.decodeFlexibleInt(forKey: .streamType)
        key = try c.decodeIfPresent(String.self, forKey: .key)
        codec = try c.decodeIfPresent(String.self, forKey: .codec)
        language = try c.decodeIfPresent(String.self, forKey: .language)
        languageCode = try c.decodeIfPresent(String.self, forKey: .languageCode)
        displayTitle = try c.decodeIfPresent(String.self, forKey: .displayTitle)
        extendedDisplayTitle = try c.decodeIfPresent(String.self, forKey: .extendedDisplayTitle)
        title = try c.decodeIfPresent(String.self, forKey: .title)
        channels = try c.decodeIfPresent(Int.self, forKey: .channels)
        width = try c.decodeIfPresent(Int.self, forKey: .width)
        height = try c.decodeIfPresent(Int.self, forKey: .height)
        selected = try c.decodeFlexibleBool(forKey: .selected)
        forced = try c.decodeFlexibleBool(forKey: .forced)
        isDefault = try c.decodeFlexibleBool(forKey: .isDefault)
    }
}

/// Intro or credits time window returned when `?includeMarkers=1` is requested.
public struct MediaMarker: Codable, Sendable, Hashable, Identifiable {
    public enum Kind: Sendable, Hashable {
        case intro
        case credits
        case other(String)
    }

    public let type: String
    public let startTimeOffset: UInt64
    public let endTimeOffset: UInt64
    public let isFinal: Bool

    public var id: String { "\(type)-\(startTimeOffset)-\(endTimeOffset)" }

    public var kind: Kind {
        switch type.lowercased() {
        case "intro": .intro
        case "credits": .credits
        default: .other(type)
        }
    }

    public func contains(positionMs: UInt64) -> Bool {
        positionMs >= startTimeOffset && positionMs < endTimeOffset
    }

    enum CodingKeys: String, CodingKey {
        case type, startTimeOffset, endTimeOffset
        case isFinal = "final"
    }

    public init(type: String, startTimeOffset: UInt64, endTimeOffset: UInt64, isFinal: Bool = false) {
        self.type = type
        self.startTimeOffset = startTimeOffset
        self.endTimeOffset = endTimeOffset
        self.isFinal = isFinal
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        type = try c.decode(String.self, forKey: .type)
        startTimeOffset = UInt64(max(0, try c.decode(Int64.self, forKey: .startTimeOffset)))
        endTimeOffset = UInt64(max(0, try c.decode(Int64.self, forKey: .endTimeOffset)))
        isFinal = try c.decodeFlexibleBool(forKey: .isFinal)
    }
}

private extension KeyedDecodingContainer {
    func decodeFlexibleBool(forKey key: Key) throws -> Bool {
        if let value = try? decodeIfPresent(Bool.self, forKey: key) { return value }
        if let value = try? decodeIfPresent(Int.self, forKey: key) { return value != 0 }
        if let value = try? decodeIfPresent(String.self, forKey: key) { return value == "1" || value.lowercased() == "true" }
        return false
    }

    func decodeFlexibleInt(forKey key: Key) throws -> Int {
        if let value = try? decode(Int.self, forKey: key) { return value }
        let raw = try decode(String.self, forKey: key)
        if let parsed = Int(raw) { return parsed }
        throw DecodingError.dataCorruptedError(forKey: key, in: self, debugDescription: "Expected integer for \(key.stringValue), got '\(raw)'")
    }
}

public struct MediaPart: Codable, Sendable, Hashable {
    public let id: Int?
    public let key: String
    public let container: String?
    public let duration: Double?
    public let streams: [MediaStream]?

    enum CodingKeys: String, CodingKey {
        case id, key, container, duration
        case streams = "Stream"
    }

    public init(id: Int? = nil, key: String, container: String? = nil, duration: Double? = nil, streams: [MediaStream]? = nil) {
        self.id = id
        self.key = key
        self.container = container
        self.duration = duration
        self.streams = streams
    }
}

/// One `Media` entry of a Plex item. EPG grid entries also carry channel and airing fields.
public struct MediaInfo: Codable, Sendable, Hashable {
    public let container: String?
    public let duration: Double?
    public let videoCodec: String?
    public let audioCodec: String?
    public let width: Int?
    public let height: Int?
    public let bitrate: Double?
    public let channelIdentifier: String?
    public let channelTitle: String?
    public let channelCallSign: String?
    public let beginsAt: Int?
    public let endsAt: Int?
    public let onAir: Bool?
    public let parts: [MediaPart]

    enum CodingKeys: String, CodingKey {
        case container, duration, videoCodec, audioCodec, width, height, bitrate
        case channelIdentifier, channelTitle, channelCallSign, beginsAt, endsAt, onAir
        case parts = "Part"
    }
}

/// A Plex metadata item: movie, show, season, episode, artist, album, track, photo, clip or channel.
public struct MediaItem: Codable, Sendable, Hashable, Identifiable {
    public let ratingKey: String
    public let key: String
    public let type: String
    public let title: String
    public let summary: String?
    public let thumb: String?
    public let art: String?
    public let year: Int?
    public let index: Int?
    public let parentIndex: Int?
    public let duration: Double?
    public let viewOffset: Double?
    public let viewCount: Int?
    public let lastViewedAt: Int?
    public let parentTitle: String?
    public let grandparentTitle: String?
    public let parentRatingKey: String?
    public let grandparentRatingKey: String?
    public let grandparentThumb: String?
    public let grandparentArt: String?
    public let leafCount: Int?
    public let viewedLeafCount: Int?
    public let media: [MediaInfo]?
    public let markers: [MediaMarker]?

    public var id: String { ratingKey }

    enum CodingKeys: String, CodingKey {
        case ratingKey, key, type, title, summary, thumb, art, year, index, parentIndex, duration, viewOffset
        case viewCount, lastViewedAt
        case parentTitle, grandparentTitle, parentRatingKey, grandparentRatingKey
        case grandparentThumb, grandparentArt, leafCount, viewedLeafCount
        case media = "Media"
        case markers = "Marker"
    }

    public enum Playable: Sendable, Equatable {
        case video
        case audio
        case image
        case live
    }

    public var firstPart: (media: MediaInfo, part: MediaPart)? {
        guard let media = media?.first, let part = media.parts.first else { return nil }
        return (media, part)
    }

    public var isWatched: Bool {
        if let viewCount, viewCount > 0 { return true }
        if let leafCount, let viewedLeafCount, leafCount > 0, viewedLeafCount >= leafCount { return true }
        return false
    }

    public var progressFraction: Double? {
        guard let offset = viewOffset, offset > 0, let duration, duration > 0 else { return nil }
        return min(1, offset / duration)
    }

    public var streams: [MediaStream] {
        firstPart?.part.streams ?? []
    }

    public var audioStreams: [MediaStream] {
        streams.filter { $0.kind == .audio }
    }

    public var subtitleStreams: [MediaStream] {
        streams.filter { $0.kind == .subtitle }
    }

    /// Returns the intro or credits marker covering `positionMs`, if any.
    public func activeMarker(at positionMs: UInt64) -> MediaMarker? {
        markers?.first { $0.contains(positionMs: positionMs) && ($0.kind == .intro || $0.kind == .credits) }
    }

    /// How this item plays, or `nil` for containers such as shows, seasons and albums.
    public var playable: Playable? {
        guard firstPart != nil else { return nil }
        switch type {
        case "movie", "episode", "clip": return isLive ? .live : .video
        case "track": return .audio
        case "photo": return .image
        case "channel": return .live
        default: return nil
        }
    }

    var isLive: Bool {
        if type == "channel" { return true }
        guard let found = firstPart else { return false }
        // EPG grid entries carry airing windows and play the tuner's live HLS stream.
        if found.media.onAir == true || found.media.beginsAt != nil { return true }
        let container = (found.part.container ?? found.media.container ?? "").lowercased()
        let isHLS = container == "m3u8" || found.part.key.hasSuffix(".m3u8")
        return isHLS && duration == nil
    }
}

/// Live TV channel from a DVR lineup.
public struct LiveChannel: Codable, Sendable, Equatable, Identifiable {
    public let id: String
    public let title: String
    public let callSign: String?
    public let vcn: String?
    public let thumb: String?

    public init(id: String, title: String, callSign: String? = nil, vcn: String? = nil, thumb: String? = nil) {
        self.id = id
        self.title = title
        self.callSign = callSign
        self.vcn = vcn
        self.thumb = thumb
    }

    enum CodingKeys: String, CodingKey {
        case id, key, identifier, title, callSign, vcn, channelVcn, thumb
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        let title = try c.decode(String.self, forKey: .title)
        self.title = title
        self.id = try c.decodeIfPresent(String.self, forKey: .id)
            ?? c.decodeIfPresent(String.self, forKey: .key)
            ?? c.decodeIfPresent(String.self, forKey: .identifier)
            ?? title
        self.callSign = try c.decodeIfPresent(String.self, forKey: .callSign)
        self.vcn = try c.decodeIfPresent(String.self, forKey: .vcn)
            ?? c.decodeIfPresent(String.self, forKey: .channelVcn)
        self.thumb = try c.decodeIfPresent(String.self, forKey: .thumb)
    }

    public func encode(to encoder: Encoder) throws {
        var c = encoder.container(keyedBy: CodingKeys.self)
        try c.encode(id, forKey: .id)
        try c.encode(title, forKey: .title)
        try c.encodeIfPresent(callSign, forKey: .callSign)
        try c.encodeIfPresent(vcn, forKey: .vcn)
        try c.encodeIfPresent(thumb, forKey: .thumb)
    }
}

/// Tuner device attached to a DVR.
public struct Tuner: Codable, Sendable, Equatable {
    public let key: String
    public let title: String?
    public let status: String?
    public let tuners: String?
}

public struct DVR: Codable, Sendable, Equatable {
    public let key: String
    public let epgIdentifier: String
    public let lineup: String
    public let devices: [Tuner]?

    enum CodingKeys: String, CodingKey {
        case key, epgIdentifier, lineup
        case devices = "Device"
    }
}

/// One program airing on a channel, projected from an EPG grid entry.
public struct EpgAiring: Sendable, Equatable, Identifiable {
    public let id: String
    public let channelIdentifier: String
    public let title: String
    public let beginsAt: Date
    public let endsAt: Date
    public let onAir: Bool
    public let item: MediaItem

    public init?(gridItem item: MediaItem) {
        guard let media = item.media?.first,
              let channel = media.channelIdentifier,
              let begins = media.beginsAt,
              let ends = media.endsAt, ends > begins
        else { return nil }
        id = "\(channel)-\(begins)-\(item.ratingKey)"
        channelIdentifier = channel
        title = item.title
        beginsAt = Date(timeIntervalSince1970: TimeInterval(begins))
        endsAt = Date(timeIntervalSince1970: TimeInterval(ends))
        onAir = media.onAir ?? false
        self.item = item
    }

    /// Fallback initializer for `/hubs/onnow/all` items that may omit `beginsAt`/`endsAt`.
    public init?(onNowItem item: MediaItem, fallbackStart: Date, fallbackEnd: Date) {
        if let exact = EpgAiring(gridItem: item) {
            self = exact
            return
        }
        guard let media = item.media?.first,
              let channel = media.channelIdentifier,
              fallbackEnd > fallbackStart
        else { return nil }
        let begins = Int(fallbackStart.timeIntervalSince1970)
        id = "\(channel)-\(begins)-\(item.ratingKey)"
        channelIdentifier = channel
        title = item.title
        beginsAt = fallbackStart
        endsAt = fallbackEnd
        onAir = media.onAir ?? true
        self.item = item
    }
}

/// Placement of an airing inside a guide window, in slot units.
public struct EpgCell: Sendable, Equatable {
    public let airing: EpgAiring
    public let startSlot: Double
    public let spanSlots: Double
}

public enum EpgGuide {
    /// Aligns `date` down to the start of its slot (for example `:00` / `:30`).
    public static func windowStart(containing date: Date, slotMinutes: Int) -> Date {
        let slot = TimeInterval(slotMinutes * 60)
        return Date(timeIntervalSince1970: (date.timeIntervalSince1970 / slot).rounded(.down) * slot)
    }

    /// Clips airings for one channel to `[start, start + slots * slotMinutes)` in start order.
    public static func row(
        _ airings: [EpgAiring],
        channel: String,
        start: Date,
        slots: Int,
        slotMinutes: Int
    ) -> [EpgCell] {
        let slotSeconds = TimeInterval(slotMinutes * 60)
        let end = start.addingTimeInterval(slotSeconds * Double(slots))
        return airings
            .filter { $0.channelIdentifier == channel && $0.endsAt > start && $0.beginsAt < end }
            .sorted { $0.beginsAt < $1.beginsAt }
            .map { airing in
                let from = max(airing.beginsAt, start)
                let to = min(airing.endsAt, end)
                return EpgCell(
                    airing: airing,
                    startSlot: from.timeIntervalSince(start) / slotSeconds,
                    spanSlots: to.timeIntervalSince(from) / slotSeconds
                )
            }
    }
}

/// Ordered music queue with repeat modes.
public struct MusicQueue: Sendable, Equatable {
    public enum Repeat: Sendable, Equatable { case off, one, all }

    public private(set) var tracks: [MediaItem]
    public private(set) var index: Int
    public var repeatMode: Repeat

    public init?(tracks: [MediaItem], startAt index: Int = 0, repeatMode: Repeat = .off) {
        let playable = tracks.filter { $0.playable == .audio }
        guard playable.indices.contains(index) else { return nil }
        self.tracks = playable
        self.index = index
        self.repeatMode = repeatMode
    }

    public var current: MediaItem { tracks[index] }
    public var upNext: ArraySlice<MediaItem> { tracks[(index + 1)...] }

    /// Advances after a track ends or the user skips. Returns `false` when the queue is finished.
    public mutating func advance() -> Bool {
        switch repeatMode {
        case .one: return true
        case .all:
            index = (index + 1) % tracks.count
            return true
        case .off:
            guard index + 1 < tracks.count else { return false }
            index += 1
            return true
        }
    }

    public mutating func previous() {
        index = repeatMode == .all ? (index - 1 + tracks.count) % tracks.count : max(0, index - 1)
    }

    public mutating func enqueue(_ track: MediaItem) {
        guard track.playable == .audio else { return }
        tracks.append(track)
    }
}

/// Playback state reported to PMS `/:/timeline`.
public enum TimelineState: String, Sendable, Equatable, Codable {
    case playing
    case paused
    case stopped
}

/// One grouped result hub from `/hubs/search`.
public struct SearchHub: Codable, Sendable, Equatable, Identifiable {
    public let hubIdentifier: String?
    public let type: String?
    public let title: String
    public let size: Int?
    public let items: [MediaItem]

    public var id: String { hubIdentifier ?? "\(type ?? "hub"):\(title)" }

    public var kind: MediaKind? {
        switch type {
        case "movie": .movies
        case "show", "season", "episode": .tv
        case "artist", "album", "track": .music
        case "photo", "photoalbum": .photos
        case "channel": .liveTV
        default: nil
        }
    }

    enum CodingKeys: String, CodingKey {
        case hubIdentifier, type, title, size
        case items = "Metadata"
    }

    public init(hubIdentifier: String? = nil, type: String? = nil, title: String, size: Int? = nil, items: [MediaItem]) {
        self.hubIdentifier = hubIdentifier
        self.type = type
        self.title = title
        self.size = size
        self.items = items
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        hubIdentifier = try c.decodeIfPresent(String.self, forKey: .hubIdentifier)
        type = try c.decodeIfPresent(String.self, forKey: .type)
        title = try c.decode(String.self, forKey: .title)
        size = try c.decodeIfPresent(Int.self, forKey: .size)
        items = try c.decodeIfPresent([MediaItem].self, forKey: .items) ?? []
    }
}

/// One paginated slice of a library section.
public struct LibraryPage: Sendable, Equatable {
    public let items: [MediaItem]
    public let offset: Int
    public let totalSize: Int

    public var hasMore: Bool { offset + items.count < totalSize }

    public init(items: [MediaItem], offset: Int, totalSize: Int) {
        self.items = items
        self.offset = offset
        self.totalSize = totalSize
    }
}

/// A section the app presents, with its items.
public struct Library: Sendable, Equatable, Identifiable {
    public let kind: MediaKind
    public let section: LibrarySection
    public let items: [MediaItem]
    public var id: String { section.key }
}

/// Alias matching the cross-platform Plex library namespace.
public typealias PlexLibrary = LibraryClient

/// Plex Media Server library access over a verified endpoint.
public enum LibraryClient {
    static let libraryIdentifier = "com.plexapp.plugins.library"

    private struct Metadata: Decodable {
        struct Container: Decodable {
            let Metadata: [MediaItem]?
            let offset: Int?
            let totalSize: Int?
            let size: Int?
        }
        let MediaContainer: Container
    }

    private struct HubMetadata: Decodable {
        struct Container: Decodable {
            let Metadata: [MediaItem]?
            let Hub: [SearchHub]?
        }
        let MediaContainer: Container
    }

    private struct Sections: Decodable {
        struct Container: Decodable { let Directory: [LibrarySection]? }
        let MediaContainer: Container
    }

    private struct DVRs: Decodable {
        struct Container: Decodable { let Dvr: [DVR]? }
        let MediaContainer: Container
    }

    private struct Channels: Decodable {
        struct Container: Decodable { let Channel: [LiveChannel]? }
        let MediaContainer: Container
    }

    private static func get<T: Decodable>(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        _ op: String,
        path: String,
        query: [(String, String)] = [],
        as type: T.Type
    ) async throws(PlexError) -> T {
        let url = try PlexURL.server(server.uri, key: path, items: query, operation: op)
        return try await ctx.json(op, url: url, as: type, token: server.accessToken)
    }

    public static func sections(_ ctx: PlexContext, _ server: VerifiedServer) async throws(PlexError) -> [LibrarySection] {
        try await get(ctx, server, "List library sections", path: "/library/sections", as: Sections.self)
            .MediaContainer.Directory ?? []
    }

    public static func items(_ ctx: PlexContext, _ server: VerifiedServer, section: String) async throws(PlexError) -> [MediaItem] {
        try await get(
            ctx, server, "List library section \(section)",
            path: "/library/sections/\(PlexURL.encodePathSegment(section))/all", as: Metadata.self
        ).MediaContainer.Metadata ?? []
    }

    /// Paginated slice of a library section with optional Plex `sort` (e.g. `"titleSort:asc"`, `"addedAt:desc"`).
    public static func itemsPage(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        sectionKey: String,
        start: Int = 0,
        size: Int = 50,
        sort: String? = nil
    ) async throws(PlexError) -> LibraryPage {
        var query: [(String, String)] = [
            ("X-Plex-Container-Start", String(max(0, start))),
            ("X-Plex-Container-Size", String(max(0, size))),
        ]
        if let sort, !sort.isEmpty {
            query.append(("sort", sort))
        }
        let container = try await get(
            ctx, server, "List library section \(sectionKey) page",
            path: "/library/sections/\(PlexURL.encodePathSegment(sectionKey))/all",
            query: query,
            as: Metadata.self
        ).MediaContainer
        let items = container.Metadata ?? []
        let offset = container.offset ?? max(0, start)
        let total = container.totalSize ?? (offset + items.count)
        return LibraryPage(items: items, offset: offset, totalSize: total)
    }

    public static func children(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        of ratingKey: String,
        includeMarkers: Bool = true
    ) async throws(PlexError) -> [MediaItem] {
        let query: [(String, String)] = includeMarkers ? [("includeMarkers", "1")] : []
        return try await get(
            ctx, server, "List children of \(ratingKey)",
            path: "/library/metadata/\(PlexURL.encodePathSegment(ratingKey))/children",
            query: query,
            as: Metadata.self
        ).MediaContainer.Metadata ?? []
    }

    /// Full metadata for one ratingKey, requesting intro/credits markers and stream info.
    public static func metadata(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        ratingKey: String,
        includeMarkers: Bool = true
    ) async throws(PlexError) -> MediaItem {
        try await item(
            ctx,
            server,
            key: "/library/metadata/\(PlexURL.encodePathSegment(ratingKey))",
            includeMarkers: includeMarkers
        )
    }

    /// One item by metadata key, for example the one a Watch Together room points at.
    public static func item(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        key: String,
        includeMarkers: Bool = true
    ) async throws(PlexError) -> MediaItem {
        let query: [(String, String)] = includeMarkers ? [("includeMarkers", "1")] : []
        let found = try await get(ctx, server, "Load \(key)", path: key, query: query, as: Metadata.self)
            .MediaContainer.Metadata?.first
        guard let found else { throw .itemNotFound(key: key, server: server.name) }
        return found
    }

    /// Continue Watching hub (`/hubs/continueWatching`). Supports both flat `Metadata` and nested `Hub` responses.
    public static func continueWatching(_ ctx: PlexContext, _ server: VerifiedServer) async throws(PlexError) -> [MediaItem] {
        let container = try await get(
            ctx, server, "Load Continue Watching",
            path: "/hubs/continueWatching",
            as: HubMetadata.self
        ).MediaContainer
        if let direct = container.Metadata {
            return direct
        }
        return container.Hub?.flatMap(\.items) ?? []
    }

    /// Global search across all library hubs (`/hubs/search?query=...`).
    public static func search(_ ctx: PlexContext, _ server: VerifiedServer, query: String) async throws(PlexError) -> [SearchHub] {
        let trimmed = query.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return [] }
        let hubs = try await get(
            ctx, server, "Search \(server.name)",
            path: "/hubs/search",
            query: [("query", trimmed)],
            as: HubMetadata.self
        ).MediaContainer.Hub ?? []
        return hubs.filter { !$0.items.isEmpty }
    }

    /// Reports playback progress to PMS (`/:/timeline`).
    public static func timeline(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        ratingKey: String,
        state: TimelineState,
        timeMs: UInt64,
        durationMs: UInt64
    ) async throws(PlexError) {
        let op = "Update playback timeline for \(ratingKey)"
        let url = try PlexURL.server(
            server.uri,
            key: "/:/timeline",
            items: [
                ("ratingKey", ratingKey),
                ("key", "/library/metadata/\(PlexURL.encode(ratingKey))"),
                ("identifier", libraryIdentifier),
                ("state", state.rawValue),
                ("time", String(timeMs)),
                ("duration", String(durationMs)),
            ],
            operation: op
        )
        _ = try await ctx.send(op, .get, url: url, token: server.accessToken)
    }

    /// Marks an item as watched (`/:/scrobble`).
    public static func scrobble(_ ctx: PlexContext, _ server: VerifiedServer, ratingKey: String) async throws(PlexError) {
        let op = "Mark \(ratingKey) watched"
        let url = try PlexURL.server(
            server.uri,
            key: "/:/scrobble",
            items: [
                ("identifier", libraryIdentifier),
                ("key", ratingKey),
            ],
            operation: op
        )
        _ = try await ctx.send(op, .get, url: url, token: server.accessToken)
    }

    /// Marks an item as unwatched (`/:/unscrobble`).
    public static func unscrobble(_ ctx: PlexContext, _ server: VerifiedServer, ratingKey: String) async throws(PlexError) {
        let op = "Mark \(ratingKey) unwatched"
        let url = try PlexURL.server(
            server.uri,
            key: "/:/unscrobble",
            items: [
                ("identifier", libraryIdentifier),
                ("key", ratingKey),
            ],
            operation: op
        )
        _ = try await ctx.send(op, .get, url: url, token: server.accessToken)
    }

    /// Persists active audio/subtitle stream selection on a Plex media part (`PUT /library/parts/{partID}`).
    /// Pass `subtitleStreamID: 0` to turn subtitles off.
    public static func selectStreams(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        partID: Int,
        audioStreamID: Int? = nil,
        subtitleStreamID: Int? = nil
    ) async throws(PlexError) {
        var items: [(String, String)] = []
        if let audioStreamID { items.append(("audioStreamID", String(audioStreamID))) }
        if let subtitleStreamID { items.append(("subtitleStreamID", String(subtitleStreamID))) }
        guard !items.isEmpty else { return }
        let op = "Select media streams for part \(partID)"
        let url = try PlexURL.server(
            server.uri,
            key: "/library/parts/\(partID)",
            items: items,
            operation: op
        )
        _ = try await ctx.send(op, .put, url: url, token: server.accessToken)
    }

    /// Every section Multiplex presents, with its items, fetched concurrently in section order.
    public static func all(_ ctx: PlexContext, _ server: VerifiedServer) async throws(PlexError) -> [Library] {
        let presented = try await sections(ctx, server).compactMap { section in
            MediaKind(sectionType: section.type).map { (kind: $0, section: section) }
        }
        let results = await withTaskGroup(of: (Int, Result<Library, PlexError>).self) { group in
            for (offset, entry) in presented.enumerated() {
                group.addTask {
                    do throws(PlexError) {
                        let loaded = try await Self.items(ctx, server, section: entry.section.key)
                        return (offset, .success(Library(kind: entry.kind, section: entry.section, items: loaded)))
                    } catch {
                        return (offset, .failure(error))
                    }
                }
            }
            var collected: [(Int, Result<Library, PlexError>)] = []
            for await result in group { collected.append(result) }
            return collected.sorted { $0.0 < $1.0 }.map(\.1)
        }
        var libraries: [Library] = []
        for result in results {
            switch result {
            case let .success(library): libraries.append(library)
            case let .failure(error): throw error
            }
        }
        return libraries
    }

    public static func dvrs(_ ctx: PlexContext, _ server: VerifiedServer) async throws(PlexError) -> [DVR] {
        try await get(ctx, server, "List DVRs", path: "/livetv/dvrs", as: DVRs.self).MediaContainer.Dvr ?? []
    }

    /// Channels through the DVR lineup, using Plex's `/livetv/epg/channels` endpoint.
    public static func channels(_ ctx: PlexContext, _ server: VerifiedServer, dvr: DVR) async throws(PlexError) -> [LiveChannel] {
        try await get(
            ctx, server, "List channels for DVR \(dvr.key)",
            path: "/livetv/epg/channels",
            query: [("lineup", dvr.lineup)],
            as: Channels.self
        ).MediaContainer.Channel ?? []
    }

    /// Downloads an external sidecar subtitle stream (WebVTT or SRT) from a verified server.
    public static func subtitleText(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        streamKey: String
    ) async throws(PlexError) -> String {
        let op = "Load subtitle stream"
        let url = try PlexURL.server(server.uri, key: streamKey, operation: op)
        let response = try await ctx.send(
            op,
            .get,
            url: url,
            token: server.accessToken,
            accept: "text/vtt, text/plain, application/x-subrip, */*"
        )
        return String(decoding: response.body, as: UTF8.self)
    }

    /// EPG grid airings overlapping `[start, end)`. Preserves literal colons in `epgIdentifier`
    /// (such as `tv.plex.providers.epg.xmltv:73`) and falls back to `/{epgIdentifier}/hubs/onnow/all`
    /// when `/grid` returns empty.
    public static func guide(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        dvr: DVR,
        from start: Date,
        to end: Date
    ) async throws(PlexError) -> [EpgAiring] {
        let provider = PlexURL.encodePathSegment(
            dvr.epgIdentifier.trimmingCharacters(in: CharacterSet(charactersIn: "/"))
        )
        let items = try await get(
            ctx, server, "Load guide for DVR \(dvr.key)",
            path: "/\(provider)/grid",
            query: [
                ("type", "1"),
                ("beginsAt<", String(Int(end.timeIntervalSince1970))),
                ("endsAt>", String(Int(start.timeIntervalSince1970))),
            ],
            as: Metadata.self
        ).MediaContainer.Metadata ?? []
        let gridAirings = items.compactMap(EpgAiring.init(gridItem:))
        if !gridAirings.isEmpty {
            return gridAirings
        }
        let onNow = try await get(
            ctx, server, "Load On Now guide for DVR \(dvr.key)",
            path: "/\(provider)/hubs/onnow/all",
            as: HubMetadata.self
        ).MediaContainer
        let fallbackItems = onNow.Metadata ?? onNow.Hub?.flatMap(\.items) ?? []
        return fallbackItems.compactMap {
            EpgAiring(onNowItem: $0, fallbackStart: start, fallbackEnd: end)
        }
    }

    /// Server-side image transcode; works for posters, stills, album art and photos.
    public static func imageURL(_ server: VerifiedServer, path: String, width: Int, height: Int) throws(PlexError) -> URL {
        try PlexURL.make(
            server.uri,
            path: "/photo/:/transcode",
            query: [
                "width": String(width),
                "height": String(height),
                "minSize": "1",
                "upscale": "1",
                "url": path,
                "X-Plex-Token": server.accessToken,
            ],
            operation: "Build image URL"
        )
    }
}
