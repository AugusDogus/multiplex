import Foundation

/// Client-side ordering for loaded library items, matching the Web and Desktop sort menu.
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

    /// Stable sort: `title` is A to Z by localized, case-insensitive title; `recentlyAdded` and
    /// `year` are newest first with undated items last. Ties keep server order.
    public func sorted(_ items: [MediaItem]) -> [MediaItem] {
        let indexed = Array(items.enumerated())
        switch self {
        case .title:
            return indexed.sorted { lhs, rhs in
                switch lhs.element.title.localizedCaseInsensitiveCompare(rhs.element.title) {
                case .orderedAscending: true
                case .orderedDescending: false
                case .orderedSame: lhs.offset < rhs.offset
                }
            }.map(\.element)
        case .recentlyAdded:
            return Self.newestFirst(indexed) { $0.addedAt }
        case .year:
            return Self.newestFirst(indexed) { $0.year }
        }
    }

    private static func newestFirst(
        _ items: [(offset: Int, element: MediaItem)],
        by key: (MediaItem) -> Int?
    ) -> [MediaItem] {
        items.sorted { lhs, rhs in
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

    /// Hero metadata under the headline: `S1 · E1 · Freedom Day · 45m left` for episodes,
    /// `1970 · 2h 24m` for movies, falling back to `heroMetadataLine` for other kinds.
    public var heroEyebrow: String? {
        guard type == "episode" else { return heroMetadataLine }
        let episodeTitle = heroHeadline == title ? nil : title
        let parts = [episodeCode, episodeTitle, remainingRuntimeLabel].compactMap { $0 }.filter { !$0.isEmpty }
        return parts.isEmpty ? heroMetadataLine : parts.joined(separator: " · ")
    }

    /// `45m left` while resuming, the full `1h` runtime otherwise, `nil` without a duration.
    private var remainingRuntimeLabel: String? {
        (viewOffset ?? 0) > 0
            ? MediaFormat.remaining(durationMs: duration, viewOffsetMs: viewOffset)
            : runtimeLabel
    }
}
