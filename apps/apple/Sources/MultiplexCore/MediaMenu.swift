/// What the `…` of a title offers, in order. A menu without entries has no button.
public enum MediaMenu {
    public enum Entry: Hashable, Sendable {
        case watchTogether, playNext, addToQueue, addToPlaylist
        case watchlist(isOn: Bool)
        case mark(MediaItem.Mark)
        /// The rating keys of the pages above a season or an episode.
        case goToShow(String), goToSeason(String)
        case download, info, removeFromContinueWatching
    }

    public enum Place: Sendable {
        case card
        /// Beside the buttons of the title's own page.
        case ownPage
        /// In the list on the page of the season or show it belongs to.
        case inParent
        /// Both: chosen in that list, with its own buttons under it.
        case chosenInParent

        fileprivate var hasButtons: Bool { self == .ownPage || self == .chosenInParent }
        fileprivate var isInParent: Bool { self == .inParent || self == .chosenInParent }
    }

    /// What the app knows of the title beyond what Plex says of it.
    public struct Facts: Sendable {
        public var canQueue = false
        /// `nil` for what cannot be on the Watchlist.
        public var isOnWatchlist: Bool?
        public var isDownloaded = false
        public var hasInfo = false
        public var isInContinueWatching = false

        public init() {}
    }

    public static func entries(for item: MediaItem, in place: Place, _ facts: Facts) -> [Entry] {
        // Channels, collections and people have nothing to act on.
        guard types.contains(item.type) else { return [] }
        var entries: [Entry] = []
        if canWatchTogether(item), !place.hasButtons { entries.append(.watchTogether) }
        // Without something like it playing there is no queue to join.
        if facts.canQueue { entries += [.playNext, .addToQueue] }
        if PlexPlaylist.kind(for: item) != nil { entries.append(.addToPlaylist) }
        if let isOn = facts.isOnWatchlist { entries.append(.watchlist(isOn: isOn)) }
        if let mark = item.markOffered(onOwnPage: place.hasButtons) { entries.append(.mark(mark)) }
        if !place.isInParent {
            switch item.type {
            case "episode":
                if let show = item.grandparentRatingKey { entries.append(.goToShow(show)) }
                if let season = item.parentRatingKey { entries.append(.goToSeason(season)) }
            case "season":
                if let show = item.parentRatingKey { entries.append(.goToShow(show)) }
            default: break
            }
        }
        if facts.isDownloaded || item.playable == .video || item.playable == .audio { entries.append(.download) }
        if facts.hasInfo { entries.append(.info) }
        if facts.isInContinueWatching { entries.append(.removeFromContinueWatching) }
        return entries
    }

    private static let types: Set = ["movie", "show", "season", "episode", "clip", "artist", "album", "track", "photo"]

    /// Whether a room can be made for `item`: itself, or what Play starts on a show or season.
    public static func canWatchTogether(_ item: MediaItem) -> Bool {
        ["movie", "show", "season", "episode", "clip"].contains(item.type)
    }
}
