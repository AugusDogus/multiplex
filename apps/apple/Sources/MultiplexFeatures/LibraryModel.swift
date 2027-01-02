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
    /// The tabs whose content the server itself sent, and not only what was kept of it.
    @ObservationIgnored private var answered: Set<LibraryTab> = []
    @ObservationIgnored private var hasTypesFromServer = false

    /// - Parameter category: For a page that shows nothing else of the library.
    init(section: LibrarySection, app: AppModel, category: LibraryCategory? = nil) {
        self.section = section
        self.app = app
        query = category.map { LibraryQuery(category: $0, sectionType: section.type) } ?? LibraryQuery(sectionType: section.type)
        if category != nil { tab = .library }
    }

    var activeType: LibraryType? { query.activeType(in: types) }

    func setQuery(_ next: LibraryQuery) {
        guard next != query else { return }
        query = next
        letters = []
        // What is here stays until the first of the new ones comes.
        #if os(tvOS)
        slots.renew()
        #else
        pages.renew()
        #endif
        Task { await loadPage() }
    }

    #if os(tvOS)
    /// Shows the Library tab filtered to a category.
    func open(_ category: LibraryCategory) {
        tab = .library
        setQuery(LibraryQuery(category: category, sectionType: section.type))
    }
    #endif

    /// Loads what `tab` shows, unless the server has sent it already.
    func load(_ tab: LibraryTab) async {
        switch tab {
        case .recommended:
            if !answered.contains(tab) { await loadHubs() }
        case .library:
            // The titles do not wait for the filters.
            async let filters: Void = hasTypesFromServer ? () : loadTypes()
            #if os(tvOS)
            if !slots.isAnswered { await loadPage() }
            #else
            if !pages.isAnswered { await loadPage() }
            #endif
            await filters
        case .collections:
            if !answered.contains(tab) { await loadCollections() }
        case .playlists:
            if !answered.contains(tab) { await loadPlaylists() }
        case .categories:
            if !answered.contains(tab) { await loadCategories() }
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
            if !hasTypesFromServer { await loadTypes() }
            #if os(tvOS)
            if slots.total == nil { return await loadPage() }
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
        if slots.total == nil || slots.isOutdated {
            await slots.load(holding: 0, isLastTime: true) { start in await page(start, from: .lastTime) }
        }
        if slots.total != nil, !slots.isOutdated { return await slots.refresh { start in await page(start) } }
        await loadPage(holding: 0)
        #else
        await pages.fill(lastTime: { await page($0, from: .lastTime) }, server: { await page($0) })
        #endif
    }

    /// Reads again what is on screen when the library is opened another time.
    func reopened() async {
        if hubs.value != nil || !types.isEmpty { await refresh() }
    }

    #if os(tvOS)
    /// Loads the page the item at `index` is on, unless it is loaded or on its way.
    func loadPage(holding index: Int) async {
        await slots.load(holding: index) { start in await page(start) }
    }
    #endif

    private func page(_ start: Int, from source: AppModel.Source = .server) async -> Result<LibraryPage, PlexError> {
        let key = section.key, query = query
        return await app.fetch(from: source) { ctx, server throws(PlexError) in
            try await LibraryClient.browse(ctx, server, sectionKey: key, query: query, start: start, size: Self.pageSize)
        }
    }

    /// Loads the letter strip. It is an extra: without it the grid still scrolls.
    func loadLetters() async {
        guard query.sortKey == LibraryQuery.titleSort else { return letters = [] }
        let key = section.key, query = query
        for source in AppModel.Source.order(isEmpty: letters.isEmpty) {
            let loaded = Loadable(await app.fetch(from: source) { ctx, server throws(PlexError) in
                try await LibraryClient.letters(ctx, server, sectionKey: key, query: query)
            }).value
            guard query == self.query else { return }
            if let loaded { letters = query.descending ? loaded.reversed() : loaded }
        }
    }

    /// Filters and sorts are extras: without them the grid still lists everything by title.
    private func loadTypes() async {
        let key = section.key
        for source in AppModel.Source.order(isEmpty: types.isEmpty) {
            let loaded = Loadable(await app.fetch(from: source) { ctx, server throws(PlexError) in
                try await LibraryClient.types(ctx, server, sectionKey: key)
            }).value
            if let loaded {
                types = loaded
                if source == .server { hasTypesFromServer = true }
            }
        }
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
        await read(.recommended, into: \.hubs) { ctx, server throws(PlexError) in
            try await LibraryClient.sectionHubs(ctx, server, sectionKey: key)
        }
    }

    private func loadCollections() async {
        let key = section.key
        await read(.collections, into: \.collections) { ctx, server throws(PlexError) in
            try await LibraryClient.collections(ctx, server, sectionKey: key)
        }
    }

    private func loadPlaylists() async {
        let key = section.key
        await read(.playlists, into: \.playlists) { ctx, server throws(PlexError) in
            try await PlaylistClient.list(ctx, server, sectionID: key)
        }
    }

    /// One of the server's playlists has changed: lists those of this library as they are now.
    func show(_ all: [PlexPlaylist]) {
        if playlists.value != nil { playlists = .loaded(PlexPlaylist.listed(inSectionType: section.type, of: all)) }
    }

    private func loadCategories() async {
        let key = section.key
        await read(.categories, into: \.categories) { ctx, server throws(PlexError) in
            try await LibraryClient.categories(ctx, server, sectionKey: key)
        }
    }

    /// What was here last time, unless something shows already, and then what the server says.
    private func read<Value>(
        _ tab: LibraryTab,
        into path: ReferenceWritableKeyPath<LibraryModel, Loadable<Value>>,
        _ work: (PlexContext, VerifiedServer) async throws(PlexError) -> Value
    ) async {
        for source in AppModel.Source.order(isEmpty: self[keyPath: path].value == nil) {
            let result = await app.fetch(from: source, work)
            apply(result, to: path)
            // An answer that was only kept is read again when the page shows another time.
            if source == .server, case .success = result, !app.watch.isDoubted { answered.insert(tab) }
        }
    }

    /// A failed reload keeps what is already shown.
    private func apply<Value>(_ result: Result<Value, PlexError>, to path: ReferenceWritableKeyPath<LibraryModel, Loadable<Value>>) {
        if case .failure = result, self[keyPath: path].value != nil { return }
        self[keyPath: path] = Loadable(result)
    }
}
#endif
