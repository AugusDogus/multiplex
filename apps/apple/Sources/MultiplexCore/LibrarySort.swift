/// Client-side ordering for loaded library items, matching the Web and Desktop sort menu.
/// `title` keeps the server's default `/all` order, which Plex already sorts by `titleSort`.
public enum LibrarySort: String, CaseIterable, Sendable {
    case recentlyAdded
    case title
    case year

    public var label: String {
        switch self {
        case .recentlyAdded: "Recently Added"
        case .title: "Title"
        case .year: "Year"
        }
    }

    /// Stable sort: equal or missing keys keep server order, and undated items sort last.
    public func sorted(_ items: [MediaItem]) -> [MediaItem] {
        let key: (MediaItem) -> Int?
        switch self {
        case .title: return items
        case .recentlyAdded: key = { $0.addedAt }
        case .year: key = { $0.year }
        }
        return items.enumerated().sorted { lhs, rhs in
            switch (key(lhs.element), key(rhs.element)) {
            case let (l?, r?) where l != r: l > r
            case (_?, nil): true
            case (nil, _?): false
            default: lhs.offset < rhs.offset
            }
        }.map(\.element)
    }
}

extension MediaItem {
    /// Hero headline: episodes present as their show, everything else by its own title.
    public var heroHeadline: String {
        guard type == "episode", let show = grandparentTitle, !show.isEmpty else { return title }
        return show
    }

    /// Hero metadata under the headline: `S1 · E1 · Freedom Day · 45 min left` for episodes,
    /// `1970 · 144 min` for movies, falling back to `heroMetadataLine` for other kinds.
    public var heroEyebrow: String? {
        guard type == "episode" else { return heroMetadataLine }
        let code: String? = switch (parentIndex, index) {
        case let (season?, episode?): "S\(season) · E\(episode)"
        case (nil, let episode?): "E\(episode)"
        default: nil
        }
        let episodeTitle = heroHeadline == title ? nil : title
        let parts = [code, episodeTitle, remainingRuntimeLabel].compactMap { $0 }.filter { !$0.isEmpty }
        return parts.isEmpty ? heroMetadataLine : parts.joined(separator: " · ")
    }

    /// `45 min left` while resuming, the full `60 min` runtime otherwise, `nil` without a duration.
    private var remainingRuntimeLabel: String? {
        guard let duration, duration > 0 else { return nil }
        let remaining = max(0, duration - (viewOffset ?? 0))
        let minutes = max(1, Int((remaining / 60_000).rounded()))
        return (viewOffset ?? 0) > 0 ? "\(minutes) min left" : "\(minutes) min"
    }
}
