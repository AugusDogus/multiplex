import Observation

/// Items that load a page at a time as they are scrolled to.
@MainActor
@Observable
public final class PagedItems {
    public private(set) var items: [MediaItem] = []
    /// `nil` until the first page answers.
    public private(set) var total: Int?
    public private(set) var failure: Problem?
    public private(set) var isLoading = false
    /// Whether the server itself said what is here, and not only what was kept of it.
    public private(set) var isAnswered = false
    /// Whether `items` and `total` are of the list before, while the first of another one is on its way.
    public private(set) var isOutdated = false
    /// Where the next page starts, which counts titles that could not be read.
    private var next = 0
    @ObservationIgnored private var generation = 0
    /// Only the newest refresh lands.
    @ObservationIgnored private var refreshes = 0

    public init() {}

    public var hasMore: Bool { isOutdated || total.map { next < $0 } ?? true }

    public func reset() {
        generation += 1
        items = []
        next = 0
        total = nil
        failure = nil
        isLoading = false
        isAnswered = false
        isOutdated = false
    }

    /// Goes over to another list. What is here stays until the first of that comes.
    public func renew() {
        let isShowing = total != nil
        generation += 1
        next = 0
        failure = nil
        isLoading = false
        isAnswered = false
        isOutdated = isShowing
    }

    /// Shows what was here `lastTime` until the server answers, or else loads the next page.
    public func fill(
        lastTime: (Int) async -> Result<LibraryPage, PlexError>, server: (Int) async -> Result<LibraryPage, PlexError>
    ) async {
        guard !isAnswered else { return await loadNext(server) }
        if items.isEmpty || isOutdated { await loadNext(lastTime) }
        if !items.isEmpty, !isOutdated, await refresh(server) { return }
        let shown = isOutdated ? 0 : items.count
        await loadNext(server)
        if shown == 0, total != nil, failure == nil, !isOutdated { isAnswered = true }
    }

    /// Loads the next page, and those after it while there is nothing in them to scroll to.
    public func loadNext(_ page: (Int) async -> Result<LibraryPage, PlexError>) async {
        guard !isLoading, hasMore else { return }
        let current = generation
        let shown = isOutdated ? 0 : items.count
        isLoading = true
        failure = nil
        repeat {
            let result = await page(next)
            guard current == generation else { return }
            switch result {
            case let .success(loaded):
                var all = isOutdated ? [] : items
                total = Self.append(loaded, to: &all)
                items = all
                isOutdated = false
                next = loaded.next
            case .failure(.cancelled):
                isLoading = false
                return
            case let .failure(error):
                // Tiles of the list before would read as the answer.
                if isOutdated { (items, total, isOutdated) = ([], nil, false) }
                failure = Problem(error)
                isLoading = false
                return
            }
        } while items.count == shown && hasMore
        isLoading = false
    }

    /// Reloads every page already here, keeping what they show until the new ones arrive. Returns whether
    /// they did.
    @discardableResult
    public func refresh(_ page: (Int) async -> Result<LibraryPage, PlexError>) async -> Bool {
        let current = generation
        refreshes += 1
        let newest = refreshes
        var fresh: [MediaItem] = []
        var freshNext = 0
        var freshTotal = Int.max
        repeat {
            guard case let .success(loaded) = await page(freshNext), current == generation, newest == refreshes else { return false }
            freshTotal = Self.append(loaded, to: &fresh)
            freshNext = loaded.next
        } while freshNext < min(next, freshTotal)
        items = fresh
        next = freshNext
        total = freshTotal
        failure = nil
        isAnswered = true
        return true
    }

    /// Adds what is new in `page` to `items` and returns how many there are in all. A server that
    /// repeats itself has nothing more to give; one whose titles cannot be read may.
    private static func append(_ page: LibraryPage, to items: inout [MediaItem]) -> Int {
        let known = Set(items.map(\.ratingKey))
        let fresh = page.items.filter { !known.contains($0.ratingKey) }
        items += fresh
        return fresh.isEmpty && !page.rows.contains { $0 == nil } ? items.count : page.totalSize
    }
}
