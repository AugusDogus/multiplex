#if os(iOS) || os(tvOS)
import MultiplexCore
import Observation

/// Items that load a page at a time as they are scrolled to.
@MainActor
@Observable
final class PagedItems {
    private(set) var items: [MediaItem] = []
    /// `nil` until the first page answers.
    private(set) var total: Int?
    private(set) var failure: String?
    private(set) var isLoading = false
    @ObservationIgnored private var generation = 0

    static let pageSize = 60

    var hasMore: Bool { total.map { items.count < $0 } ?? true }

    func reset() {
        generation += 1
        items = []
        total = nil
        failure = nil
        isLoading = false
    }

    func loadNext(_ page: (Int) async -> Result<LibraryPage, PlexError>) async {
        guard !isLoading, hasMore else { return }
        let current = generation
        isLoading = true
        failure = nil
        let result = await page(items.count)
        guard current == generation else { return }
        isLoading = false
        switch result {
        case let .success(loaded):
            let known = Set(items.map(\.ratingKey))
            let fresh = loaded.items.filter { !known.contains($0.ratingKey) }
            items += fresh
            // A server that repeats itself has nothing more to give.
            total = fresh.isEmpty ? items.count : max(loaded.totalSize, items.count)
        case .failure(.cancelled):
            break
        case let .failure(error):
            failure = error.userFacingMessage
        }
    }

    /// Loads everything up to `index` in one request, for jumping far down a list. A page already
    /// on its way is waited for first.
    func load(through index: Int, _ page: (_ start: Int, _ size: Int) async -> Result<LibraryPage, PlexError>) async {
        while isLoading {
            do { try await Task.sleep(for: .milliseconds(50)) } catch { return }
        }
        guard index >= items.count else { return }
        await loadNext { start in await page(start, index - start + Self.pageSize) }
    }

    /// Replaces what is shown with a fresh first page, keeping the old one until it arrives.
    func refresh(_ page: (Int) async -> Result<LibraryPage, PlexError>) async {
        generation += 1
        let current = generation
        isLoading = false
        guard case let .success(loaded) = await page(0), current == generation else { return }
        items = loaded.items
        total = max(loaded.totalSize, items.count)
    }
}
#endif
