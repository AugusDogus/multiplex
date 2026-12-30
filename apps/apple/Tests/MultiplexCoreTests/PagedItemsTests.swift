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

    @Test func whatWasHereLastTimeIsNoAnswer() async throws {
        let kept = try Shelf(70), server = try Shelf(80)
        let gone: (Int) async -> Result<LibraryPage, PlexError> = { _ in .failure(.transport(operation: "Browse", url: "https://haus", reason: "gone")) }
        let left: (Int) async -> Result<LibraryPage, PlexError> = { _ in .failure(.cancelled(operation: "Browse")) }
        let pages = PagedItems()
        // The page goes away before the server answers, which happens as a tab opens.
        await pages.fill(lastTime: kept.page, server: left)
        #expect(pages.items.count == 60 && pages.total == 70 && !pages.isAnswered)
        await pages.fill(lastTime: kept.page, server: gone)
        #expect(pages.items.count == 60 && !pages.isAnswered)
        await pages.fill(lastTime: kept.page, server: server.page)
        #expect(pages.items.count == 60 && pages.total == 80 && pages.isAnswered && pages.failure == nil)
        await pages.fill(lastTime: kept.page, server: server.page)
        #expect(pages.items.count == 80 && server.starts == [0, 60])
        // Nothing was kept.
        let bare = PagedItems()
        await bare.fill(lastTime: left, server: gone)
        #expect(bare.items.isEmpty && bare.failure != nil && !bare.isAnswered)
        await bare.fill(lastTime: left, server: server.page)
        #expect(bare.items.count == 60 && bare.isAnswered)
    }

    @Test func aPageThatArrivesAfterARefreshLeavesNoGap() async throws {
        let shelf = try Shelf(200)
        let pages = PagedItems()
        await pages.loadNext(shelf.page)
        await pages.loadNext(shelf.page)
        // A title left the library, which is why it refreshes.
        shelf.titles.remove(at: 5)
        shelf.held = [0]
        let refreshing = Task { _ = await pages.refresh(shelf.page) }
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
