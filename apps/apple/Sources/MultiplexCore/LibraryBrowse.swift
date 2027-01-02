import Foundation

/// How a library section can be browsed, from `Meta.Type[]` of `includeMeta=1`: the item types it
/// holds and the filters and sorts the server offers for each.
public struct LibraryType: Codable, Sendable, Hashable, Identifiable {
    public let key: String
    public let type: String
    public let title: String
    public let active: Bool
    public let filters: [LibraryFilter]
    public let sorts: [LibrarySortOption]

    public var id: String { key }

    /// Plex's number for the type (`2` for shows), read from its `key`.
    public var number: String? { LibraryQuery.parameters(of: key).first { $0.name == "type" }?.value }

    enum CodingKeys: String, CodingKey {
        case key, type, title, active
        case filters = "Filter"
        case sorts = "Sort"
    }

    public init(key: String, type: String, title: String, active: Bool = false, filters: [LibraryFilter] = [], sorts: [LibrarySortOption] = []) {
        self.key = key
        self.type = type
        self.title = title
        self.active = active
        self.filters = filters
        self.sorts = sorts
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        key = try c.decode(String.self, forKey: .key)
        type = try c.decode(String.self, forKey: .type)
        title = try c.decode(String.self, forKey: .title)
        active = try c.decodeFlexibleBool(forKey: .active)
        filters = try c.decodeIfPresent([LibraryFilter].self, forKey: .filters) ?? []
        sorts = try c.decodeIfPresent([LibrarySortOption].self, forKey: .sorts) ?? []
    }
}

public struct LibraryFilter: Codable, Sendable, Hashable, Identifiable {
    /// The query parameter (`genre`).
    public let filter: String
    public let filterType: String
    /// Server path listing the filter's values.
    public let key: String
    public let title: String

    public var id: String { filter }
    /// On or off (`Unwatched`) rather than a choice of values.
    public var isToggle: Bool { filterType == "boolean" }

    public init(filter: String, filterType: String, key: String, title: String) {
        self.filter = filter
        self.filterType = filterType
        self.key = key
        self.title = title
    }
}

public struct LibrarySortOption: Codable, Sendable, Hashable, Identifiable {
    public let key: String
    public let title: String
    public let defaultDirection: String?

    public var id: String { key }
    public var descendsByDefault: Bool { defaultDirection == "desc" }

    public init(key: String, title: String, defaultDirection: String? = nil) {
        self.key = key
        self.title = title
        self.defaultDirection = defaultDirection
    }
}

/// One value a filter offers (`Drama`).
public struct LibraryFilterValue: Decodable, Sendable, Hashable, Identifiable {
    public let key: String
    public let title: String
    public var id: String { key }

    public init(key: String, title: String) {
        self.key = key
        self.title = title
    }
}

/// Titles under one letter of a library.
public struct LibraryLetter: Decodable, Sendable, Hashable, Identifiable {
    public let title: String
    public let size: Int
    public var id: String { title }

    public init(title: String, size: Int) {
        self.title = title
        self.size = size
    }

    /// Where `letter`'s titles start in the whole list.
    public static func offset(of letter: LibraryLetter, in letters: [LibraryLetter]) -> Int {
        letters.prefix { $0 != letter }.reduce(0) { $0 + $1.size }
    }

    /// The letter the title at `index` is under.
    public static func at(_ index: Int, in letters: [LibraryLetter]) -> LibraryLetter? {
        var end = 0
        return letters.first { letter in
            end += letter.size
            return index < end
        }
    }
}

/// An art tile on the Categories tab. `key` is a filtered listing of the same section.
public struct LibraryCategory: Decodable, Sendable, Hashable, Identifiable {
    public let key: String
    public let title: String
    public let thumb: String?
    public let art: String?
    public var id: String { key }

    public init(key: String, title: String, thumb: String? = nil, art: String? = nil) {
        self.key = key
        self.title = title
        self.thumb = thumb
        self.art = art
    }
}

/// What the Library tab shows: item type, sort and filters. Starts at Title, ascending.
public struct LibraryQuery: Sendable, Hashable {
    public static let titleSort = "titleSort"

    public private(set) var typeNumber: String?
    public private(set) var sortKey: String
    public private(set) var descending: Bool
    /// Filter values by query parameter.
    public private(set) var filters: [String: String]

    public init(typeNumber: String? = nil, sortKey: String = titleSort, descending: Bool = false, filters: [String: String] = [:]) {
        self.typeNumber = typeNumber
        self.sortKey = sortKey
        self.descending = descending
        self.filters = filters
    }

    /// The whole of a section: what its type usually holds (movies, shows, artists), by title.
    public init(sectionType: String) {
        self.init(typeNumber: Self.typeNumbers[sectionType])
    }

    /// Plex's numbers for the item type each section type lists first. Photo sections mix albums
    /// and photos, so they list without one.
    private static let typeNumbers = ["movie": "1", "show": "2", "artist": "8"]

    /// The listing a category tile opens: the section filtered to that category.
    public init(category: LibraryCategory, sectionType: String) {
        var typeNumber = Self.typeNumbers[sectionType]
        var filters: [String: String] = [:]
        for (name, value) in Self.parameters(of: category.key) {
            switch name {
            case "type": typeNumber = value
            case "sort": break
            case _ where name.hasPrefix("X-Plex-"): break
            default: filters[name] = value
            }
        }
        self.init(typeNumber: typeNumber, filters: filters)
    }

    /// The type being shown: the chosen one, else the server's active one, else its first.
    public func activeType(in types: [LibraryType]) -> LibraryType? {
        types.first { typeNumber != nil && $0.number == typeNumber } ?? types.first(where: \.active) ?? types.first
    }

    /// Each type has its own filters and sorts, so changing it starts over.
    public func selecting(type: LibraryType) -> LibraryQuery {
        LibraryQuery(typeNumber: type.number)
    }

    /// Sorts by `sort`; choosing the active sort flips its direction.
    public func choosing(sort: LibrarySortOption) -> LibraryQuery {
        var next = self
        next.descending = sort.key == sortKey ? !descending : sort.descendsByDefault
        next.sortKey = sort.key
        return next
    }

    /// Sets `filter` to `value`, or clears it when it is already set to that.
    public func toggling(_ filter: LibraryFilter, value: String = "1") -> LibraryQuery {
        var next = self
        next.filters[filter.filter] = filters[filter.filter] == value ? nil : value
        return next
    }

    public func clearingFilters() -> LibraryQuery {
        var next = self
        next.filters = [:]
        return next
    }

    public var isFiltered: Bool { !filters.isEmpty }

    /// Query items for `/library/sections/{key}/all`, in a stable order.
    public var items: [(String, String)] {
        var items: [(String, String)] = []
        if let typeNumber { items.append(("type", typeNumber)) }
        items += filters.sorted { $0.key < $1.key }.map { ($0.key, $0.value) }
        items.append(("sort", "\(sortKey):\(descending ? "desc" : "asc")"))
        return items
    }

    static func parameters(of key: String) -> [(name: String, value: String)] {
        (URLComponents(string: key)?.queryItems ?? []).compactMap { item in
            item.value.map { (item.name, $0) }
        }
    }
}

/// The five views of one library, in order.
public enum LibraryTab: String, CaseIterable, Sendable, Hashable, Codable {
    case recommended
    case library
    case collections
    case playlists
    case categories

    public var label: String {
        switch self {
        case .recommended: "Recommended"
        case .library: "Library"
        case .collections: "Collections"
        case .playlists: "Playlists"
        case .categories: "Categories"
        }
    }

    public var emptyMessage: String {
        switch self {
        case .recommended: "Nothing recommended in this library yet."
        case .library: "Nothing in this library matches."
        case .collections: "No collections in this library."
        case .playlists: "No playlists in this library."
        case .categories: "No categories in this library."
        }
    }
}

/// A library the switcher can open, on any server. Remembered between launches.
public enum LibraryRef: Sendable, Hashable, Codable {
    case section(server: String, key: String)
    case liveTV(server: String)
    /// This device's downloads, which need no server.
    case downloads

    public var server: String? {
        switch self {
        case let .section(server, _), let .liveTV(server): server
        case .downloads: nil
        }
    }
}

/// The libraries one server offers, as far as they are known.
public struct ServerLibraries: Sendable, Equatable, Identifiable {
    public enum Load: Sendable, Equatable {
        case loading
        case loaded(sections: [LibrarySection], hasLiveTV: Bool)
        case failed
    }

    public let server: VerifiedServer
    public var load: Load
    public var id: String { server.machineIdentifier }

    public init(server: VerifiedServer, load: Load = .loading) {
        self.server = server
        self.load = load
    }

    public var sections: [LibrarySection] {
        guard case let .loaded(sections, _) = load else { return [] }
        return sections
    }

    public var hasLiveTV: Bool {
        guard case let .loaded(_, hasLiveTV) = load else { return false }
        return hasLiveTV
    }

    public func contains(_ ref: LibraryRef) -> Bool {
        switch ref {
        case let .section(machine, key): machine == id && sections.contains { $0.key == key }
        case let .liveTV(machine): machine == id && hasLiveTV
        case .downloads: false
        }
    }
}

extension LibraryRef {
    /// The library to open: the last one used while it still exists, then the first pinned one, then
    /// the first. The active server's come before any other's, because opening one elsewhere stops
    /// playback and leaves the room. `nil` while the active server's are still loading, and when it
    /// has none but `isInUse` by a room or the player.
    public static func opening(
        last: LibraryRef?,
        pins: [PinnedSource],
        servers: [ServerLibraries],
        activeServer: String?,
        isInUse: Bool = false
    ) -> LibraryRef? {
        if last == .downloads { return last }
        let active = servers.filter { $0.id == activeServer }
        if let here = preferred(last: last, pins: pins, in: active) { return here }
        if isInUse || active.contains(where: { $0.load == .loading }) { return nil }
        return preferred(last: last, pins: pins, in: servers)
    }

    private static func preferred(last: LibraryRef?, pins: [PinnedSource], in servers: [ServerLibraries]) -> LibraryRef? {
        if let last, servers.contains(where: { $0.contains(last) }) { return last }
        let pinned = pins.lazy.compactMap(LibraryRef.init(pin:)).first { ref in servers.contains { $0.contains(ref) } }
        if let pinned { return pinned }
        for libraries in servers {
            if let section = libraries.sections.first { return .section(server: libraries.id, key: section.key) }
            if libraries.hasLiveTV { return .liveTV(server: libraries.id) }
        }
        return nil
    }

    /// The library a Plex sidebar pin names; `nil` for pins Multiplex cannot browse.
    public init?(pin: PinnedSource) {
        guard pin.providerIdentifier == LibraryClient.libraryIdentifier else { return nil }
        self = .section(server: pin.machineIdentifier, key: pin.directoryID)
    }
}

extension LibraryClient {
    private struct Browse: Decodable {
        struct Container: Decodable {
            let Metadata: Listing<MediaItem>?
            let totalSize: Int?
        }
        let MediaContainer: Container
    }

    private struct Types: Decodable {
        struct Meta: Decodable { let `Type`: Listing<LibraryType>? }
        struct Container: Decodable {
            let Meta: Meta

            enum CodingKeys: CodingKey { case Meta }

            init(from decoder: Decoder) throws {
                let c = try decoder.container(keyedBy: CodingKeys.self)
                Meta = try c.contains(.Meta) ? c.decode(Types.Meta.self, forKey: .Meta) : Types.Meta(Type: nil)
            }
        }
        let MediaContainer: Container
    }

    private struct Directory<Entry: Decodable>: Decodable {
        struct Container: Decodable { let Directory: Listing<Entry>? }
        let MediaContainer: Container
    }

    private struct Hubs: Decodable {
        struct Container: Decodable { let Hub: Listing<SearchHub>? }
        let MediaContainer: Container
    }

    private static func load<T: Decodable>(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        _ op: String,
        key: String,
        items: [(String, String)] = [],
        as type: T.Type
    ) async throws(PlexError) -> T {
        let url = try PlexURL.server(server.uri, key: key, items: items, operation: op)
        return try await ctx.json(op, url: url, as: type, token: server.accessToken)
    }

    private static func pageItems(start: Int, size: Int) -> [(String, String)] {
        [("X-Plex-Container-Start", String(max(0, start))), ("X-Plex-Container-Size", String(max(1, size)))]
    }

    private static func page(_ container: Browse.Container, start: Int, size: Int) -> LibraryPage {
        LibraryPage(rows: container.Metadata?.rows ?? [], offset: max(0, start), totalSize: container.totalSize, asked: max(1, size))
    }

    /// The item types a section holds with their filters and sorts
    /// (`GET /library/sections/{key}/all?includeMeta=1`, without items). Empty for sections the
    /// server describes nothing for.
    public static func types(_ ctx: PlexContext, _ server: VerifiedServer, sectionKey: String) async throws(PlexError) -> [LibraryType] {
        try await load(
            ctx, server, "Load filters for library section \(sectionKey)",
            key: "/library/sections/\(PlexURL.encodePathSegment(sectionKey))/all",
            items: [("includeMeta", "1")] + pageItems(start: 0, size: 1),
            as: Types.self
        ).MediaContainer.Meta.Type?.elements ?? []
    }

    /// One page of a section as `query` sorts and filters it.
    public static func browse(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        sectionKey: String,
        query: LibraryQuery,
        start: Int = 0,
        size: Int = 60
    ) async throws(PlexError) -> LibraryPage {
        let container = try await load(
            ctx, server, "Browse library section \(sectionKey)",
            key: "/library/sections/\(PlexURL.encodePathSegment(sectionKey))/all",
            items: query.items + pageItems(start: start, size: size),
            as: Browse.self
        ).MediaContainer
        return page(container, start: start, size: size)
    }

    /// The values `filter` offers, from its own `key`.
    public static func values(_ ctx: PlexContext, _ server: VerifiedServer, of filter: LibraryFilter) async throws(PlexError) -> [LibraryFilterValue] {
        try await load(ctx, server, "List \(filter.title) filters", key: filter.key, as: Directory<LibraryFilterValue>.self)
            .MediaContainer.Directory?.elements ?? []
    }

    /// Art tiles for the Categories tab. Sections without categories answer 404, which reads as none.
    public static func categories(_ ctx: PlexContext, _ server: VerifiedServer, sectionKey: String) async throws(PlexError) -> [LibraryCategory] {
        do throws(PlexError) {
            return try await load(
                ctx, server, "List categories in library section \(sectionKey)",
                key: "/library/sections/\(PlexURL.encodePathSegment(sectionKey))/categories",
                as: Directory<LibraryCategory>.self
            ).MediaContainer.Directory?.elements ?? []
        } catch let .httpStatus(_, _, status) where status == 404 {
            return []
        } catch {
            throw error
        }
    }

    /// The server's home hubs (`GET /hubs`) with Plex's titles, without empty ones, without
    /// Continue Watching, which Home shows as its own row, and without playlists.
    public static func homeHubs(_ ctx: PlexContext, _ server: VerifiedServer, count: Int = 8) async throws(PlexError) -> [SearchHub] {
        let hubs = try await load(
            ctx, server, "Load home hubs",
            key: "/hubs", items: [("count", String(max(1, count)))], as: Hubs.self
        ).MediaContainer.Hub?.elements ?? []
        return hubs.filter { !$0.isContinueWatching && !$0.isPlaylists && !$0.title.isEmpty && !$0.items.isEmpty }
    }

    /// Shelves of titles like `ratingKey` (`GET /library/metadata/{id}/related`), without empty ones.
    public static func related(_ ctx: PlexContext, _ server: VerifiedServer, to ratingKey: String, count: Int = 16) async throws(PlexError) -> [SearchHub] {
        let hubs = try await load(
            ctx, server, "Load titles related to \(ratingKey)",
            key: "/library/metadata/\(PlexURL.encodePathSegment(ratingKey))/related",
            items: [("count", String(max(1, count)))],
            as: Hubs.self
        ).MediaContainer.Hub?.elements ?? []
        return hubs.filter { !$0.title.isEmpty && !$0.items.isEmpty }
    }

    /// How many titles start with each letter, in title order, for jumping through a library.
    public static func letters(_ ctx: PlexContext, _ server: VerifiedServer, sectionKey: String, query: LibraryQuery) async throws(PlexError) -> [LibraryLetter] {
        try await load(
            ctx, server, "List first letters in library section \(sectionKey)",
            key: "/library/sections/\(PlexURL.encodePathSegment(sectionKey))/firstCharacter",
            items: query.items.filter { $0.0 != "sort" },
            as: Directory<LibraryLetter>.self
        ).MediaContainer.Directory?.elements ?? []
    }

    /// One page of a hub's full list, from its `key`.
    public static func hubPage(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        key: String,
        start: Int = 0,
        size: Int = 60
    ) async throws(PlexError) -> LibraryPage {
        let container = try await load(ctx, server, "Load \(key)", key: key, items: pageItems(start: start, size: size), as: Browse.self).MediaContainer
        return page(container, start: start, size: size)
    }

    /// What the library switcher lists for `server`: the sections Multiplex presents and whether
    /// it has Live TV. Live TV is optional, so a server without a DVR still lists its sections.
    public static func catalog(_ ctx: PlexContext, _ server: VerifiedServer) async throws(PlexError) -> (sections: [LibrarySection], hasLiveTV: Bool) {
        let presented = try await sections(ctx, server).filter { MediaKind(sectionType: $0.type) != nil }
        let hasLiveTV: Bool
        do throws(PlexError) {
            hasLiveTV = try await !dvrs(ctx, server).isEmpty
        } catch {
            hasLiveTV = false
        }
        return (presented, hasLiveTV)
    }
}
