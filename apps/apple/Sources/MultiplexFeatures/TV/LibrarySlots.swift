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
        pages = [:]
        places = []
        inFlight = []
    }

    func load(holding index: Int, _ fetch: (_ start: Int) async -> Result<LibraryPage, PlexError>) async {
        let page = index / LibraryModel.pageSize
        guard pages[page] == nil, inFlight.insert(page).inserted else { return }
        await fill(page, fetch)
    }

    /// Reloads the pages already here, keeping what they show until the new ones arrive.
    func refresh(_ fetch: (_ start: Int) async -> Result<LibraryPage, PlexError>) async {
        for page in pages.keys.sorted() { await fill(page, fetch) }
    }

    private func fill(_ page: Int, _ fetch: (_ start: Int) async -> Result<LibraryPage, PlexError>) async {
        let current = generation
        let result = await fetch(page * LibraryModel.pageSize)
        guard current == generation else { return }
        inFlight.remove(page)
        switch result {
        case let .success(loaded):
            pages[page] = loaded.rows
            total = loaded.totalSize
            let gaps = Set(pages.flatMap { page, rows in rows.indices.filter { rows[$0] == nil }.map { page * LibraryModel.pageSize + $0 } })
            places = (0..<loaded.totalSize).filter { !gaps.contains($0) }
            failure = nil
        case .failure(.cancelled):
            break
        case let .failure(error):
            failure = Problem(error)
        }
    }
}
#endif
