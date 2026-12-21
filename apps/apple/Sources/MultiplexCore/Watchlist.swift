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
        struct Container: Decodable { let Metadata: [WatchlistItem]? }
        let MediaContainer: Container
    }

    /// Discover can only watchlist movies and shows.
    static let watchlistableTypes: Set<String> = ["movie", "show"]

    /// The Discover key for a library item, from its `plex://<type>/<key>` GUID. `nil` when the
    /// item has no Plex agent GUID or is not a movie or show, so it cannot be watchlisted.
    public static func discoverRatingKey(for item: MediaItem) -> String? {
        guard watchlistableTypes.contains(item.type), let guid = item.guid,
              let components = URLComponents(string: guid), components.scheme == "plex",
              let host = components.host, watchlistableTypes.contains(host)
        else { return nil }
        let key = components.path.split(separator: "/").last.map(String.init) ?? ""
        return key.isEmpty ? nil : key
    }

    /// One page of the Watchlist (`GET /library/sections/watchlist/all`).
    public static func list(
        _ ctx: PlexContext,
        token: String,
        start: Int = 0,
        size: Int = 50
    ) async throws(PlexError) -> [WatchlistItem] {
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
        return try await ctx.json(op, url: url, as: Page.self, token: token).MediaContainer.Metadata ?? []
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
