import Foundation
import Testing
@testable import MultiplexCore

@Suite("Items a page at a time")
@MainActor
struct PagedItemsTests {
    /// A library whose pages of 60 can be held back until the test lets them go.
    @MainActor private final class Shelf {
        var titles: [MediaItem]
        var held: Set<Int> = []
        private(set) var starts: [Int] = []

        init(_ count: Int) throws {
            titles = try (0..<count).map { try Fixtures.makeTestItem(ratingKey: "\($0)") }
        }

        func page(_ start: Int) async -> Result<LibraryPage, PlexError> {
            starts.append(start)
            let page = LibraryPage(rows: Array(titles.dropFirst(start).prefix(60)), offset: start, totalSize: titles.count, asked: 60)
            while held.contains(start) { await Task.yield() }
            return .success(page)
        }
    }

    @Test func refreshingKeepsEveryPageAlreadyScrolledTo() async throws {
        let shelf = try Shelf(200)
        let pages = PagedItems()
        await pages.loadNext(shelf.page)
        await pages.loadNext(shelf.page)
        shelf.titles[70] = try Fixtures.makeTestItem(ratingKey: "70", title: "Watched")
        await pages.refresh(shelf.page)
        #expect(pages.items.count == 120)
        #expect(pages.items.dropFirst(70).first?.title == "Watched")
        #expect(pages.total == 200)
    }

    @Test func aPageThatArrivesAfterARefreshLeavesNoGap() async throws {
        let shelf = try Shelf(200)
        let pages = PagedItems()
        await pages.loadNext(shelf.page)
        await pages.loadNext(shelf.page)
        // A title left the library, which is why it refreshes.
        shelf.titles.remove(at: 5)
        shelf.held = [0]
        let refreshing = Task { await pages.refresh(shelf.page) }
        while shelf.starts.count < 3 { await Task.yield() }
        shelf.held = [0, 120]
        let scrolling = Task { await pages.loadNext(shelf.page) }
        while !shelf.starts.contains(120) { await Task.yield() }
        shelf.held = [120]
        await refreshing.value
        shelf.held = []
        await scrolling.value
        #expect(pages.items.map(\.ratingKey) == shelf.titles.prefix(180).map(\.ratingKey))
        #expect(!pages.isLoading)
    }

    @Test func aFailedRefreshKeepsWhatIsShown() async throws {
        let shelf = try Shelf(200)
        let pages = PagedItems()
        await pages.loadNext(shelf.page)
        await pages.loadNext(shelf.page)
        await pages.refresh { start in start == 0 ? await shelf.page(0) : .failure(.noServerFound) }
        #expect(pages.items.count == 120)
    }
}
