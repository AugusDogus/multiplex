import Observation

/// Items that load a page at a time as they are scrolled to.
@MainActor
@Observable
public final class PagedItems {
    public private(set) var items: [MediaItem] = []
    /// `nil` until the first page answers.
    public private(set) var total: Int?
    public private(set) var failure: String?
    public private(set) var isLoading = false
    @ObservationIgnored private var generation = 0
    /// Only the newest refresh lands.
    @ObservationIgnored private var refreshes = 0

    public init() {}

    public var hasMore: Bool { total.map { items.count < $0 } ?? true }

    public func reset() {
        generation += 1
        items = []
        total = nil
        failure = nil
        isLoading = false
    }

    public func loadNext(_ page: (Int) async -> Result<LibraryPage, PlexError>) async {
        guard !isLoading, hasMore else { return }
        let current = generation
        isLoading = true
        failure = nil
        let result = await page(items.count)
        guard current == generation else { return }
        isLoading = false
        switch result {
        case let .success(loaded):
            total = Self.append(loaded, to: &items)
        case .failure(.cancelled):
            break
        case let .failure(error):
            failure = error.userFacingMessage
        }
    }

    /// Reloads every page already here, keeping what they show until the new ones arrive.
    public func refresh(_ page: (Int) async -> Result<LibraryPage, PlexError>) async {
        let current = generation
        refreshes += 1
        let newest = refreshes
        var fresh: [MediaItem] = []
        var freshTotal = Int.max
        repeat {
            guard case let .success(loaded) = await page(fresh.count), current == generation, newest == refreshes else { return }
            freshTotal = Self.append(loaded, to: &fresh)
        } while fresh.count < min(items.count, freshTotal)
        items = fresh
        total = freshTotal
    }

    /// Adds what is new in `page` to `items` and returns how many there are in all. A server that
    /// repeats itself has nothing more to give.
    private static func append(_ page: LibraryPage, to items: inout [MediaItem]) -> Int {
        let known = Set(items.map(\.ratingKey))
        let fresh = page.items.filter { !known.contains($0.ratingKey) }
        items += fresh
        return fresh.isEmpty ? items.count : max(page.totalSize, items.count)
    }
}
