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

public struct MediaPart: Codable, Sendable, Hashable {
    public let key: String
    public let container: String?
    public let duration: Double?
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
    public let parentTitle: String?
    public let grandparentTitle: String?
    public let parentRatingKey: String?
    public let grandparentRatingKey: String?
    public let media: [MediaInfo]?

    public var id: String { ratingKey }

    enum CodingKeys: String, CodingKey {
        case ratingKey, key, type, title, summary, thumb, art, year, index, parentIndex, duration, viewOffset
        case parentTitle, grandparentTitle, parentRatingKey, grandparentRatingKey
        case media = "Media"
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

/// A section the app presents, with its items.
public struct Library: Sendable, Equatable, Identifiable {
    public let kind: MediaKind
    public let section: LibrarySection
    public let items: [MediaItem]
    public var id: String { section.key }
}

/// Plex Media Server library access over a verified endpoint.
public enum LibraryClient {
    private struct Metadata: Decodable {
        struct Container: Decodable {
            let Metadata: [MediaItem]?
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
            path: "/library/sections/\(PlexURL.encode(section))/all", as: Metadata.self
        ).MediaContainer.Metadata ?? []
    }

    public static func children(_ ctx: PlexContext, _ server: VerifiedServer, of ratingKey: String) async throws(PlexError) -> [MediaItem] {
        try await get(
            ctx, server, "List children of \(ratingKey)",
            path: "/library/metadata/\(PlexURL.encode(ratingKey))/children", as: Metadata.self
        ).MediaContainer.Metadata ?? []
    }

    /// One item by metadata key, for example the one a Watch Together room points at.
    public static func item(_ ctx: PlexContext, _ server: VerifiedServer, key: String) async throws(PlexError) -> MediaItem {
        let found = try await get(ctx, server, "Load \(key)", path: key, as: Metadata.self).MediaContainer.Metadata?.first
        guard let found else { throw .itemNotFound(key: key, server: server.name) }
        return found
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

    /// EPG grid airings overlapping `[start, end)`.
    public static func guide(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        dvr: DVR,
        from start: Date,
        to end: Date
    ) async throws(PlexError) -> [EpgAiring] {
        let items = try await get(
            ctx, server, "Load guide for DVR \(dvr.key)",
            path: "/\(PlexURL.encode(dvr.epgIdentifier))/grid",
            query: [
                ("type", "1"),
                ("beginsAt<", String(Int(end.timeIntervalSince1970))),
                ("endsAt>", String(Int(start.timeIntervalSince1970))),
            ],
            as: Metadata.self
        ).MediaContainer.Metadata ?? []
        return items.compactMap(EpgAiring.init(gridItem:))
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
