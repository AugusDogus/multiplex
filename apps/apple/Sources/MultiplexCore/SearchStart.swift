import Foundation

/// The last searches of each Plex profile on this device, newest first.
public struct RecentSearches: Codable, Sendable, Equatable {
    public static let limit = 5

    private var words: [String: [String]] = [:]

    public init() {}

    public func of(_ profile: String) -> [String] { words[profile] ?? [] }

    /// Puts `search` first. The same words, whatever their case, are not listed twice.
    public mutating func remember(_ search: String, for profile: String) {
        let search = search.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !search.isEmpty else { return }
        let others = of(profile).filter { $0.lowercased() != search.lowercased() }
        words[profile] = Array(([search] + others).prefix(Self.limit))
    }

    public mutating func forget(_ search: String, for profile: String) {
        words[profile]?.removeAll { $0 == search }
    }

    public mutating func forgetAll(for profile: String) { words[profile] = nil }
}

extension ServerLibraries {
    /// The film and show libraries whose categories the search page offers: the pinned ones in their order, or
    /// else the first ones of the server.
    public func toBrowse(pins: [PinnedSource], limit: Int = 3) -> [LibrarySection] {
        let films = sections.filter { ["movie", "show"].contains($0.type) }
        let pinned = pins.compactMap(LibraryRef.init(pin:)).compactMap { ref in
            films.first { ref == .section(server: id, key: $0.key) }
        }
        return Array((pinned.isEmpty ? films : pinned).prefix(limit))
    }
}

extension [LibraryCategory] {
    /// The ones people look for first, in this order. A server lists its own by the alphabet, which starts with odd
    /// ones in a large library.
    private static let known = [
        "action", "comedy", "drama", "science fiction", "horror", "animation", "adventure", "fantasy", "thriller", "romance",
        "crime", "documentary", "family", "mystery",
    ]

    /// What the search page shows of them: the known ones, then the server's own order.
    public func toBrowse(limit: Int = 6) -> [LibraryCategory] {
        let known = Self.known.compactMap { name in first { $0.title.lowercased() == name } }
        return Array((known + filter { !known.contains($0) }).prefix(limit))
    }
}

/// How many rows stand in for what is still on its way.
public enum Skeletons {
    /// Enough rows of `rowHeight` that the bottom edge of a page of `height` cuts the last one, and never under four.
    public static func rows(filling height: Double, rowHeight: Double) -> Int {
        guard rowHeight > 0, height.isFinite else { return 4 }
        return max(4, Int((height / rowHeight).rounded(.up)) + 1)
    }
}
