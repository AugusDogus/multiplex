import Foundation

/// A Plex library collection (`type="collection"`), e.g. "Sci-Fi Classics" in Movies.
public struct PlexCollection: Codable, Sendable, Hashable, Identifiable {
    public let ratingKey: String
    public let key: String
    public let title: String
    public let summary: String?
    public let thumb: String?
    public let art: String?
    public let childCount: Int?

    public var id: String { ratingKey }

    enum CodingKeys: String, CodingKey {
        case ratingKey, key, title, summary, thumb, art, childCount
    }

    public init(
        ratingKey: String,
        key: String,
        title: String,
        summary: String? = nil,
        thumb: String? = nil,
        art: String? = nil,
        childCount: Int? = nil
    ) {
        self.ratingKey = ratingKey
        self.key = key
        self.title = title
        self.summary = summary
        self.thumb = thumb
        self.art = art
        self.childCount = childCount
    }

    /// The collection a listed item stands for, such as a search result; `nil` for anything else.
    public init?(_ item: MediaItem) {
        guard item.type == "collection" else { return nil }
        self.init(
            ratingKey: item.ratingKey, key: item.key, title: item.title, summary: item.summary,
            thumb: item.thumb, art: item.art, childCount: item.childCount
        )
    }

    /// PMS sends `childCount` as a number or a numeric string depending on version.
    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        ratingKey = try c.decode(String.self, forKey: .ratingKey)
        key = try c.decode(String.self, forKey: .key)
        title = try c.decode(String.self, forKey: .title)
        summary = try c.decodeIfPresent(String.self, forKey: .summary)
        thumb = try c.decodeIfPresent(String.self, forKey: .thumb)
        art = try c.decodeIfPresent(String.self, forKey: .art)
        childCount = c.decodeOptionalFlexibleInt(forKey: .childCount)
    }
}

extension LibraryClient {
    private struct CollectionList: Decodable {
        struct Container: Decodable { let Metadata: Listing<PlexCollection>? }
        let MediaContainer: Container
    }

    private struct CollectionChildren: Decodable {
        struct Container: Decodable { let Metadata: Listing<MediaItem>? }
        let MediaContainer: Container
    }

    /// Collections in one library section (`GET /library/sections/{key}/collections`).
    public static func collections(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        sectionKey: String
    ) async throws(PlexError) -> [PlexCollection] {
        let op = "List collections in library section \(sectionKey)"
        let url = try PlexURL.server(
            server.uri,
            key: "/library/sections/\(PlexURL.encodePathSegment(sectionKey))/collections",
            operation: op
        )
        return try await ctx.json(op, url: url, as: CollectionList.self, token: server.accessToken)
            .MediaContainer.Metadata?.elements ?? []
    }

    /// Items in one collection (`GET /library/collections/{ratingKey}/children`).
    public static func collectionItems(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        collection ratingKey: String
    ) async throws(PlexError) -> [MediaItem] {
        let op = "List items in collection \(ratingKey)"
        let url = try PlexURL.server(
            server.uri,
            key: "/library/collections/\(PlexURL.encodePathSegment(ratingKey))/children",
            operation: op
        )
        return try await ctx.json(op, url: url, as: CollectionChildren.self, token: server.accessToken)
            .MediaContainer.Metadata?.elements ?? []
    }
}
