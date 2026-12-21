import Foundation
import Testing
@testable import MultiplexCore

@Suite("Library sort and hero presentation")
struct LibrarySortTests {
    private func item(_ json: String) throws -> MediaItem {
        try JSONDecoder().decode(MediaItem.self, from: Data(json.utf8))
    }

    @Test func recentlyAddedOrdersByAddedAtDescendingWithUndatedLast() throws {
        let angry = try item(#"{"ratingKey":"1","key":"/k/1","type":"movie","title":"12 Angry Men","year":1957,"addedAt":100}"#)
        let smith = try item(#"{"ratingKey":"2","key":"/k/2","type":"movie","title":"Mr. & Mrs. Smith","year":2005,"addedAt":300}"#)
        let upside = try item(#"{"ratingKey":"3","key":"/k/3","type":"movie","title":"Upside Down","year":2012,"addedAt":200}"#)
        let undated = try item(#"{"ratingKey":"4","key":"/k/4","type":"movie","title":"Undated"}"#)
        let serverOrder = [angry, undated, smith, upside]

        #expect(LibrarySort.recentlyAdded.sorted(serverOrder).map(\.ratingKey) == ["2", "3", "1", "4"])
        #expect(LibrarySort.title.sorted(serverOrder).map(\.ratingKey) == ["1", "2", "4", "3"])
        #expect(LibrarySort.year.sorted(serverOrder).map(\.ratingKey) == ["3", "2", "1", "4"])
        #expect(LibrarySort.allCases.map(\.label) == ["Recently Added", "Title", "Year"])
    }

    @Test func heroHeadlinesTheShowAndEyebrowsTheEpisode() throws {
        let resuming = try item(#"""
        {"ratingKey":"10","key":"/k/10","type":"episode","title":"Freedom Day","grandparentTitle":"Silo","parentIndex":1,"index":1,"duration":3600000,"viewOffset":900000}
        """#)
        #expect(resuming.heroHeadline == "Silo")
        #expect(resuming.heroEyebrow == "S1 · E1 · Freedom Day · 45m left")

        let fresh = try item(#"""
        {"ratingKey":"11","key":"/k/11","type":"episode","title":"Freedom Day","grandparentTitle":"Silo","parentIndex":1,"index":1,"duration":3600000}
        """#)
        #expect(fresh.heroEyebrow == "S1 · E1 · Freedom Day · 1h")

        let movie = try item(#"{"ratingKey":"12","key":"/k/12","type":"movie","title":"Patton","year":1970,"duration":8640000}"#)
        #expect(movie.heroHeadline == "Patton")
        #expect(movie.heroEyebrow == "1970 · 2h 24m")
    }

    @Test func titleSortIsLocalizedCaseInsensitiveAndStableOnTies() throws {
        let zulu = try item(#"{"ratingKey":"1","key":"/k/1","type":"movie","title":"zulu"}"#)
        let alpha = try item(#"{"ratingKey":"2","key":"/k/2","type":"movie","title":"Alpha"}"#)
        let bravo = try item(#"{"ratingKey":"3","key":"/k/3","type":"movie","title":"bravo"}"#)
        let alphaAgain = try item(#"{"ratingKey":"4","key":"/k/4","type":"movie","title":"ALPHA"}"#)
        #expect(LibrarySort.title.sorted([zulu, alpha, bravo, alphaAgain]).map(\.ratingKey) == ["2", "4", "3", "1"])
    }
}
