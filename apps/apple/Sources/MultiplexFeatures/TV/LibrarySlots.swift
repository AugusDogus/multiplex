#if os(tvOS)
import MultiplexCore
import Observation

/// A library as one place per item, filled in page by page wherever it is looked at, so the letter
/// strip can go straight to `X` without loading everything before it.
@MainActor
@Observable
final class LibrarySlots {
    /// `nil` until the first page answers.
    private(set) var total: Int?
    private(set) var failure: Problem?
    /// Whether the server itself said what is here, and not only what was kept of it.
    private(set) var isAnswered = false
    /// Whether what is here is of the list before, while the first of another one is on its way.
    private(set) var isOutdated = false
    /// The places to show, in order: every one but those whose title could not be read.
    private(set) var places: [Int] = []
    private var pages: [Int: [MediaItem?]] = [:]
    @ObservationIgnored private var inFlight: Set<Int> = []
    @ObservationIgnored private var generation = 0

    /// The item at `index`; `nil` while its page is not here yet.
    func item(at index: Int) -> MediaItem? {
        let page = pages[index / LibraryModel.pageSize] ?? []
        let offset = index % LibraryModel.pageSize
        return page.indices.contains(offset) ? page[offset] : nil
    }

    /// The place shown at `index`, or the first after it.
    func shown(from index: Int) -> Int { places.first { $0 >= index } ?? index }

    func reset() {
        generation += 1
        total = nil
        failure = nil
        isAnswered = false
        pages = [:]
        places = []
        inFlight = []
        isOutdated = false
    }

    /// Goes over to another list. What is here stays until the first of that comes.
    func renew() {
        guard total != nil else { return reset() }
        generation += 1
        failure = nil
        isAnswered = false
        inFlight = []
        isOutdated = true
    }

    func load(holding index: Int, isLastTime: Bool = false, _ fetch: (_ start: Int) async -> Result<LibraryPage, PlexError>) async {
        let page = index / LibraryModel.pageSize
        // While it is not known how long the new list is, only its start can be asked for.
        guard isOutdated ? page == 0 : pages[page] == nil, inFlight.insert(page).inserted else { return }
        let isFirst = pages.isEmpty || isOutdated
        if await fill(page, fetch), isFirst, !isLastTime { isAnswered = true }
    }

    /// Reloads the pages already here, keeping what they show until the new ones arrive.
    func refresh(_ fetch: (_ start: Int) async -> Result<LibraryPage, PlexError>) async {
        var all = !pages.isEmpty
        for page in pages.keys.sorted() where await !fill(page, fetch) { all = false }
        if all { isAnswered = true }
    }

    /// Returns whether the page came.
    @discardableResult
    private func fill(_ page: Int, _ fetch: (_ start: Int) async -> Result<LibraryPage, PlexError>) async -> Bool {
        let current = generation
        let result = await fetch(page * LibraryModel.pageSize)
        guard current == generation else { return false }
        inFlight.remove(page)
        switch result {
        case let .success(loaded):
            if isOutdated { (pages, isOutdated) = ([:], false) }
            pages[page] = loaded.rows
            total = loaded.totalSize
            let gaps = Set(pages.flatMap { page, rows in rows.indices.filter { rows[$0] == nil }.map { page * LibraryModel.pageSize + $0 } })
            places = (0..<loaded.totalSize).filter { !gaps.contains($0) }
            failure = nil
            return true
        case .failure(.cancelled):
            break
        case let .failure(error):
            // Tiles of the list before would read as the answer.
            if isOutdated { (pages, places, total, isOutdated) = ([:], [], nil, false) }
            failure = Problem(error)
        }
        return false
    }
}
#endif
