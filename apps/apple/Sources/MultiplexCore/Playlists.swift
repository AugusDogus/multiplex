import Foundation

/// A Plex Media Server playlist (`type="playlist"`).
public struct PlexPlaylist: Codable, Sendable, Hashable, Identifiable {
    /// What a playlist holds; Plex playlists never mix kinds.
    public enum Kind: String, Codable, Sendable, Hashable, CaseIterable {
        case video
        case audio
        case photo
    }

    public let ratingKey: String
    public let key: String
    public let title: String
    public let kind: Kind
    public let smart: Bool
    public let leafCount: Int?
    /// Total runtime in milliseconds.
    public let duration: Double?
    public let thumb: String?
    public let composite: String?

    public var id: String { ratingKey }

    enum CodingKeys: String, CodingKey {
        case ratingKey, key, title, smart, leafCount, duration, thumb, composite
        case kind = "playlistType"
    }

    public init(
        ratingKey: String,
        key: String,
        title: String,
        kind: Kind,
        smart: Bool = false,
        leafCount: Int? = nil,
        duration: Double? = nil,
        thumb: String? = nil,
        composite: String? = nil
    ) {
        self.ratingKey = ratingKey
        self.key = key
        self.title = title
        self.kind = kind
        self.smart = smart
        self.leafCount = leafCount
        self.duration = duration
        self.thumb = thumb
        self.composite = composite
    }

    /// PMS sends `smart` as a bool or `0`/`1`, and `leafCount` as a number or numeric string.
    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        ratingKey = try c.decode(String.self, forKey: .ratingKey)
        key = try c.decode(String.self, forKey: .key)
        title = try c.decode(String.self, forKey: .title)
        kind = try c.decode(Kind.self, forKey: .kind)
        smart = try c.decodeFlexibleBool(forKey: .smart)
        leafCount = c.decodeOptionalFlexibleInt(forKey: .leafCount)
        duration = try c.decodeIfPresent(Double.self, forKey: .duration)
        thumb = try c.decodeIfPresent(String.self, forKey: .thumb)
        composite = try c.decodeIfPresent(String.self, forKey: .composite)
    }

    /// Those of `all` that a library of `sectionType` lists: the ones that hold its kind of titles.
    public static func listed(inSectionType sectionType: String, of all: [PlexPlaylist]) -> [PlexPlaylist] {
        let kind: Kind? = switch MediaKind(sectionType: sectionType) {
        case .movies, .tv: .video
        case .music: .audio
        case .photos: .photo
        case .liveTV, nil: nil
        }
        return all.filter { $0.kind == kind }
    }

    /// The playlist kind that holds `item`, or `nil` for containers (shows, albums) and Live TV.
    public static func kind(for item: MediaItem) -> Kind? {
        switch item.playable {
        case .video: .video
        case .audio: .audio
        case .image: .photo
        case .live, nil: nil
        }
    }
}

/// An entry of a playlist put in another place.
public struct PlaylistMove: Sendable, Equatable {
    public let id: Int
    /// The entry it goes behind; `nil` puts it first.
    public let after: Int?
    /// The playlist once it is there.
    public let items: [MediaItem]

    /// - Parameter gap: The space it is dropped in, counted while it is still in its old place.
    /// - Returns: `nil` when it stays where it is, or when the server gave no number to move it by.
    public init?(_ items: [MediaItem], from index: Int, toGap gap: Int) {
        guard items.indices.contains(index), (0...items.count).contains(gap), gap != index, gap != index + 1,
              let id = items[index].playlistItemID
        else { return nil }
        var moved = items
        let item = moved.remove(at: index)
        let place = gap > index ? gap - 1 : gap
        if place > 0, moved[place - 1].playlistItemID == nil { return nil }
        after = place > 0 ? moved[place - 1].playlistItemID : nil
        moved.insert(item, at: place)
        self.id = id
        self.items = moved
    }
}

/// Plex Media Server playlists over a verified endpoint (`/playlists`).
public enum PlaylistClient {
    private struct Playlists: Decodable {
        struct Container: Decodable { let Metadata: Listing<PlexPlaylist>? }
        let MediaContainer: Container
    }

    private struct Items: Decodable {
        struct Container: Decodable { let Metadata: Listing<MediaItem>? }
        let MediaContainer: Container
    }

    /// The `server://` URI Plex playlist writes use to name library items on `server`.
    public static func itemURI(_ server: VerifiedServer, ratingKeys: [String]) -> String {
        let keys = ratingKeys.map(PlexURL.encodePathSegment).joined(separator: ",")
        return "server://\(server.machineIdentifier)/\(LibraryClient.libraryIdentifier)/library/metadata/\(keys)"
    }

    /// Playlists on the server (`GET /playlists`), optionally only those matching one library
    /// section's media kind (`sectionID`).
    public static func list(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        sectionID: String? = nil
    ) async throws(PlexError) -> [PlexPlaylist] {
        let op = "List playlists on \(server.name)"
        let query: [(String, String)] = sectionID.map { [("sectionID", $0)] } ?? []
        let url = try PlexURL.server(server.uri, key: "/playlists", items: query, operation: op)
        return try await ctx.json(op, url: url, as: Playlists.self, token: server.accessToken)
            .MediaContainer.Metadata?.elements ?? []
    }

    /// Items in one playlist, in playlist order (`GET /playlists/{ratingKey}/items`).
    public static func items(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        playlist ratingKey: String
    ) async throws(PlexError) -> [MediaItem] {
        let op = "List items in playlist \(ratingKey)"
        let url = try PlexURL.server(
            server.uri,
            key: "/playlists/\(PlexURL.encodePathSegment(ratingKey))/items",
            operation: op
        )
        return try await ctx.json(op, url: url, as: Items.self, token: server.accessToken)
            .MediaContainer.Metadata?.elements ?? []
    }

    /// Creates a regular (non-smart) playlist holding `ratingKeys`
    /// (`POST /playlists?type=...&title=...&smart=0&uri=server://...`).
    public static func create(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        title: String,
        kind: PlexPlaylist.Kind,
        ratingKeys: [String]
    ) async throws(PlexError) -> PlexPlaylist {
        let op = "Create playlist"
        let trimmed = title.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { throw .encoding(operation: op, reason: "a playlist needs a title") }
        guard !ratingKeys.isEmpty else { throw .encoding(operation: op, reason: "a playlist needs at least one item") }
        let url = try PlexURL.server(
            server.uri,
            key: "/playlists",
            items: [
                ("type", kind.rawValue),
                ("title", trimmed),
                ("smart", "0"),
                ("uri", itemURI(server, ratingKeys: ratingKeys)),
            ],
            operation: op
        )
        let created = try await ctx.json(op, .post, url: url, as: Playlists.self, token: server.accessToken)
            .MediaContainer.Metadata?.elements.first
        guard let created else {
            throw .decoding(operation: op, url: url.absoluteString, reason: "the response named no created playlist")
        }
        return created
    }

    /// Appends `ratingKeys` to a playlist (`PUT /playlists/{ratingKey}/items?uri=server://...`).
    public static func add(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        playlist ratingKey: String,
        ratingKeys: [String]
    ) async throws(PlexError) {
        let op = "Add to playlist \(ratingKey)"
        guard !ratingKeys.isEmpty else { throw .encoding(operation: op, reason: "no items were chosen") }
        let url = try PlexURL.server(
            server.uri,
            key: "/playlists/\(PlexURL.encodePathSegment(ratingKey))/items",
            items: [("uri", itemURI(server, ratingKeys: ratingKeys))],
            operation: op
        )
        _ = try await ctx.send(op, .put, url: url, token: server.accessToken)
    }

    /// Puts an entry in another place (`PUT /playlists/{ratingKey}/items/{id}/move?after=...`).
    public static func move(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        playlist ratingKey: String,
        _ move: PlaylistMove
    ) async throws(PlexError) {
        let op = "Move an item in playlist \(ratingKey)"
        let url = try PlexURL.server(
            server.uri,
            key: "/playlists/\(PlexURL.encodePathSegment(ratingKey))/items/\(move.id)/move",
            items: move.after.map { [("after", String($0))] } ?? [],
            operation: op
        )
        _ = try await ctx.send(op, .put, url: url, token: server.accessToken)
    }

    /// Takes an entry out (`DELETE /playlists/{ratingKey}/items/{id}`). The title stays in its library.
    public static func remove(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        playlist ratingKey: String,
        item id: Int
    ) async throws(PlexError) {
        let op = "Remove an item from playlist \(ratingKey)"
        let url = try PlexURL.server(
            server.uri,
            key: "/playlists/\(PlexURL.encodePathSegment(ratingKey))/items/\(id)",
            operation: op
        )
        _ = try await ctx.send(op, .delete, url: url, token: server.accessToken)
    }

    /// Deletes a playlist (`DELETE /playlists/{ratingKey}`). Library items are untouched.
    public static func delete(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        playlist ratingKey: String
    ) async throws(PlexError) {
        let op = "Delete playlist \(ratingKey)"
        let url = try PlexURL.server(
            server.uri,
            key: "/playlists/\(PlexURL.encodePathSegment(ratingKey))",
            operation: op
        )
        _ = try await ctx.send(op, .delete, url: url, token: server.accessToken)
    }
}
