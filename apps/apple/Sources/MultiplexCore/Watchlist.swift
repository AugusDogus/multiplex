import Foundation

/// One title on the account's Plex Discover Watchlist. Discover metadata is not a library
/// item: `ratingKey` is the Discover key, and `guid` (`plex://movie/...`) links it to any
/// matching item on a media server.
public struct WatchlistItem: Codable, Sendable, Hashable, Identifiable {
    public let ratingKey: String
    public let guid: String?
    public let type: String
    public let title: String
    public let year: Int?
    public let thumb: String?
    public let art: String?

    public var id: String { ratingKey }

    public init(
        ratingKey: String,
        guid: String? = nil,
        type: String,
        title: String,
        year: Int? = nil,
        thumb: String? = nil,
        art: String? = nil
    ) {
        self.ratingKey = ratingKey
        self.guid = guid
        self.type = type
        self.title = title
        self.year = year
        self.thumb = thumb
        self.art = art
    }
}

/// The account's Plex Discover Watchlist (`discover.provider.plex.tv`, or the emulator origin),
/// authorized with the account token rather than a media server token.
public enum WatchlistClient {
    private struct Page: Decodable {
        struct Container: Decodable {
            let Metadata: Listing<WatchlistItem>?
            let totalSize: Int?
        }
        let MediaContainer: Container
    }

    /// Discover can only watchlist movies and shows.
    static let watchlistableTypes: Set<String> = ["movie", "show"]
    /// Titles per `GET /library/sections/watchlist/all` page.
    public static let pageSize = 50
    /// `all` stops after this many pages (500 titles) even if Discover reports more.
    public static let maxPages = 10

    /// The Discover key for a library item, from its `plex://<type>/<key>` GUID. `nil` when the
    /// item has no Plex agent GUID, is not a movie or show, or the key is not one alphanumeric
    /// path segment, so it cannot be watchlisted.
    public static func discoverRatingKey(for item: MediaItem) -> String? {
        let scheme = "plex://"
        guard watchlistableTypes.contains(item.type), let guid = item.guid, guid.hasPrefix(scheme) else { return nil }
        let parts = guid.dropFirst(scheme.count).split(separator: "/", omittingEmptySubsequences: false)
        guard parts.count == 2, watchlistableTypes.contains(String(parts[0])) else { return nil }
        let key = parts[1]
        guard !key.isEmpty, key.allSatisfy({ $0.isASCII && ($0.isLetter || $0.isNumber) }) else { return nil }
        return String(key)
    }

    /// The whole Watchlist, page by page, until Discover's `totalSize` is reached (at most
    /// `maxPages` pages of `pageSize`). A response without `totalSize` is the whole list.
    public static func all(_ ctx: PlexContext, token: String) async throws(PlexError) -> [WatchlistItem] {
        var items: [WatchlistItem] = []
        var seen: Set<String> = []
        var start = 0
        for _ in 0..<maxPages {
            let page = try await fetchPage(ctx, token: token, start: start, size: pageSize)
            let rows = page.Metadata?.rows ?? []
            for item in rows.compactMap({ $0 }) where seen.insert(item.ratingKey).inserted {
                items.append(item)
            }
            start += rows.count
            guard !rows.isEmpty, let total = page.totalSize, start < total else { break }
        }
        return items
    }

    /// One page of the Watchlist (`GET /library/sections/watchlist/all`).
    public static func list(
        _ ctx: PlexContext,
        token: String,
        start: Int = 0,
        size: Int = 50
    ) async throws(PlexError) -> [WatchlistItem] {
        try await fetchPage(ctx, token: token, start: start, size: size).Metadata?.elements ?? []
    }

    private static func fetchPage(
        _ ctx: PlexContext,
        token: String,
        start: Int,
        size: Int
    ) async throws(PlexError) -> Page.Container {
        let op = "Load Plex Watchlist"
        let url = try PlexURL.make(
            ctx.endpoints.discover,
            path: "/library/sections/watchlist/all",
            items: [
                ("X-Plex-Container-Start", String(max(0, start))),
                ("X-Plex-Container-Size", String(max(1, size))),
            ],
            operation: op
        )
        return try await ctx.json(op, url: url, as: Page.self, token: token).MediaContainer
    }

    /// Adds a Discover title (`PUT /actions/addToWatchlist?ratingKey=...`).
    public static func add(_ ctx: PlexContext, token: String, ratingKey: String) async throws(PlexError) {
        try await mutate(ctx, token: token, path: "/actions/addToWatchlist", ratingKey: ratingKey, op: "Add \(ratingKey) to Watchlist")
    }

    /// Removes a Discover title (`PUT /actions/removeFromWatchlist?ratingKey=...`).
    public static func remove(_ ctx: PlexContext, token: String, ratingKey: String) async throws(PlexError) {
        try await mutate(ctx, token: token, path: "/actions/removeFromWatchlist", ratingKey: ratingKey, op: "Remove \(ratingKey) from Watchlist")
    }

    private static func mutate(
        _ ctx: PlexContext,
        token: String,
        path: String,
        ratingKey: String,
        op: String
    ) async throws(PlexError) {
        let url = try PlexURL.make(ctx.endpoints.discover, path: path, items: [("ratingKey", ratingKey)], operation: op)
        _ = try await ctx.send(op, .put, url: url, token: token)
    }
}
