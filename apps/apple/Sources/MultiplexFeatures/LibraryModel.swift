#if os(iOS) || os(tvOS)
import MultiplexCore
import Observation

/// Something a page loads for itself.
enum Loadable<Value: Sendable>: Sendable {
    case loading
    case loaded(Value)
    case failed(Problem)

    init(_ result: Result<Value, PlexError>) {
        switch result {
        case let .success(value): self = .loaded(value)
        // Whoever asked left the page, and nothing went wrong.
        case .failure(.cancelled): self = .loading
        case let .failure(error): self = .failed(Problem(error))
        }
    }

    var isLoading: Bool {
        if case .loading = self { return true }
        return false
    }

    var failure: Problem? {
        if case let .failed(problem) = self { return problem }
        return nil
    }

    var value: Value? {
        if case let .loaded(value) = self { return value }
        return nil
    }
}

/// One library's five tabs. Each loads when it is first shown and is kept while the library stays
/// open.
@MainActor
@Observable
final class LibraryModel {
    static let pageSize = 60

    let section: LibrarySection
    var tab = LibraryTab.recommended
    private(set) var query: LibraryQuery
    private(set) var types: [LibraryType] = []
    private(set) var values: [LibraryFilter: Loadable<[LibraryFilterValue]>] = [:]
    #if os(tvOS)
    let slots = LibrarySlots()
    #else
    let pages = PagedItems()
    #endif
    /// First letters of every title, while the list is sorted by title.
    private(set) var letters: [LibraryLetter] = []
    private(set) var hubs = Loadable<[SearchHub]>.loading
    private(set) var collections = Loadable<[PlexCollection]>.loading
    private(set) var playlists = Loadable<[PlexPlaylist]>.loading
    private(set) var categories = Loadable<[LibraryCategory]>.loading
    @ObservationIgnored private let app: AppModel

    init(section: LibrarySection, app: AppModel) {
        self.section = section
        self.app = app
        query = LibraryQuery(sectionType: section.type)
    }

    var activeType: LibraryType? { query.activeType(in: types) }

    func setQuery(_ next: LibraryQuery) {
        guard next != query else { return }
        query = next
        letters = []
        #if os(tvOS)
        slots.reset()
        #else
        pages.reset()
        #endif
        Task { await loadPage() }
    }

    /// Shows the Library tab filtered to a category.
    func open(_ category: LibraryCategory) {
        tab = .library
        setQuery(LibraryQuery(category: category, sectionType: section.type))
    }

    /// Loads what `tab` shows, unless it already has it.
    func load(_ tab: LibraryTab) async {
        switch tab {
        case .recommended:
            if hubs.value == nil { await loadHubs() }
        case .library:
            if types.isEmpty { await loadTypes() }
            #if os(tvOS)
            if slots.total == nil { await loadPage() }
            #else
            if pages.items.isEmpty { await loadPage() }
            #endif
        case .collections:
            if collections.value == nil { await loadCollections() }
        case .playlists:
            if playlists.value == nil { await loadPlaylists() }
        case .categories:
            if categories.value == nil { await loadCategories() }
        }
    }

    /// The server is back: reads what is on screen again, and what could not be read meanwhile.
    func serverReturned() async {
        await refresh()
        #if os(tvOS)
        for tab in LibraryTab.allCases { await load(tab) }
        await loadLetters()
        #endif
    }

    /// Reloads what is on screen without clearing it first.
    func refresh() async {
        switch tab {
        case .recommended: await loadHubs()
        case .library:
            if types.isEmpty { await loadTypes() }
            #if os(tvOS)
            if slots.total == nil { await loadPage() }
            await slots.refresh { start in await page(start) }
            #else
            await pages.refresh { start in await page(start) }
            #endif
        case .collections: await loadCollections()
        case .playlists: await loadPlaylists()
        case .categories: await loadCategories()
        }
    }

    func loadPage() async {
        #if os(tvOS)
        await loadPage(holding: 0)
        #else
        await pages.loadNext { start in await page(start) }
        #endif
    }

    #if os(tvOS)
    /// Loads the page the item at `index` is on, unless it is loaded or on its way.
    func loadPage(holding index: Int) async {
        await slots.load(holding: index) { start in await page(start) }
    }
    #endif

    private func page(_ start: Int) async -> Result<LibraryPage, PlexError> {
        let key = section.key, query = query
        return await app.fetch { ctx, server throws(PlexError) in
            try await LibraryClient.browse(ctx, server, sectionKey: key, query: query, start: start, size: Self.pageSize)
        }
    }

    /// Loads the letter strip. It is an extra: without it the grid still scrolls.
    func loadLetters() async {
        guard query.sortKey == LibraryQuery.titleSort else { return letters = [] }
        let key = section.key, query = query
        let loaded = Loadable(await app.fetch { ctx, server throws(PlexError) in
            try await LibraryClient.letters(ctx, server, sectionKey: key, query: query)
        }).value ?? []
        guard query == self.query else { return }
        letters = query.descending ? loaded.reversed() : loaded
    }

    /// Filters and sorts are extras: without them the grid still lists everything by title.
    private func loadTypes() async {
        let key = section.key
        let result = await app.fetch { ctx, server throws(PlexError) in
            try await LibraryClient.types(ctx, server, sectionKey: key)
        }
        types = Loadable(result).value ?? []
        // Fetched now, so opening a filter's submenu never waits.
        await loadValues()
    }

    /// The choices of every filter the active type offers.
    func loadValues() async {
        for filter in activeType?.filters ?? [] where !filter.isToggle && values[filter]?.value == nil {
            values[filter] = Loadable(await app.fetch { ctx, server throws(PlexError) in
                try await LibraryClient.values(ctx, server, of: filter)
            })
        }
    }

    private func loadHubs() async {
        let key = section.key
        apply(await app.fetch { ctx, server throws(PlexError) in
            try await LibraryClient.sectionHubs(ctx, server, sectionKey: key)
        }, to: \.hubs)
    }

    private func loadCollections() async {
        let key = section.key
        apply(await app.fetch { ctx, server throws(PlexError) in
            try await LibraryClient.collections(ctx, server, sectionKey: key)
        }, to: \.collections)
    }

    private func loadPlaylists() async {
        let key = section.key
        apply(await app.fetch { ctx, server throws(PlexError) in
            try await PlaylistClient.list(ctx, server, sectionID: key)
        }, to: \.playlists)
    }

    private func loadCategories() async {
        let key = section.key
        apply(await app.fetch { ctx, server throws(PlexError) in
            try await LibraryClient.categories(ctx, server, sectionKey: key)
        }, to: \.categories)
    }

    /// A failed reload keeps what is already shown.
    private func apply<Value>(_ result: Result<Value, PlexError>, to path: ReferenceWritableKeyPath<LibraryModel, Loadable<Value>>) {
        if case .failure = result, self[keyPath: path].value != nil { return }
        self[keyPath: path] = Loadable(result)
    }
}
#endif
