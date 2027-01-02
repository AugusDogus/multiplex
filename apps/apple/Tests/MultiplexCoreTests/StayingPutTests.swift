import Foundation
import Testing
@testable import MultiplexCore

@Suite("Rows that stay where they are")
struct SettledRowsTests {
    @Test func aRowThatIsLateNeverPushesWhatIsSeen() {
        var rows = SettledRows<String>()
        rows.settle(["continue", "added"], seen: [])
        #expect(rows.shown == ["continue", "added"] && rows.waiting.isEmpty)
        rows.settle(["rooms", "continue", "released", "added", "rediscover"], seen: ["continue", "added"])
        #expect(rows.shown == ["continue", "added", "rediscover"])
        #expect(rows.waiting == ["rooms", "released"])
        rows.takeAll()
        #expect(rows.shown == ["rooms", "continue", "released", "added", "rediscover"] && rows.waiting.isEmpty)
    }

    @Test func aRowUnderWhatIsSeenGoesInAtOnce() {
        var rows = SettledRows<String>()
        rows.settle(["continue", "added", "rediscover"], seen: [])
        rows.settle(["continue", "released", "added", "rediscover"], seen: ["continue"])
        #expect(rows.shown == ["continue", "released", "added", "rediscover"] && rows.waiting.isEmpty)
    }

    @Test func whileNobodyLooksEveryRowTakesItsPlace() {
        var rows = SettledRows<String>()
        rows.settle(["continue", "added"], seen: [])
        rows.settle(["rooms", "continue", "added"], seen: [])
        #expect(rows.shown == ["rooms", "continue", "added"])
    }

    @Test func aRowThatIsGoneLeavesAndAnotherOrderWaits() {
        var rows = SettledRows<String>()
        rows.settle(["a", "b", "c", "d"], seen: [])
        rows.settle(["c", "a", "d"], seen: ["a", "b", "c"])
        #expect(rows.shown == ["a", "c", "d"])
        // All that was seen is gone, so there is nothing left to hold still.
        rows.settle(["x", "y"], seen: ["a", "c"])
        #expect(rows.shown == ["x", "y"])
    }
}

@Suite("Another sort or filter")
@MainActor
struct RenewedItemsTests {
    private typealias Answer = Result<LibraryPage, PlexError>

    private func page(_ keys: [String], total: Int? = nil) throws -> Answer {
        .success(LibraryPage(rows: try keys.map { try Fixtures.makeTestItem(ratingKey: $0) }, offset: 0, totalSize: total ?? keys.count, asked: 60))
    }

    private let nothingKept: (Int) async -> Answer = { _ in .failure(.cancelled(operation: "Browse")) }

    @Test func tilesAndCountStayUntilTheNewOnesAreHere() async throws {
        let pages = PagedItems(), old = try page(["1", "2"]), new = try page(["3"])
        await pages.fill(lastTime: nothingKept) { _ in old }
        pages.renew()
        #expect(pages.items.map(\.ratingKey) == ["1", "2"] && pages.total == 2 && pages.isOutdated && !pages.isAnswered)
        await pages.fill(lastTime: nothingKept) { _ in
            #expect(pages.items.map(\.ratingKey) == ["1", "2"] && pages.total == 2)
            return new
        }
        #expect(pages.items.map(\.ratingKey) == ["3"] && pages.total == 1 && !pages.isOutdated && pages.isAnswered)
    }

    @Test func aListOpenedBeforeIsThereBeforeTheServerAnswers() async throws {
        let pages = PagedItems(), old = try page(["1"]), kept = try page(["2"]), new = try page(["2", "3"])
        await pages.fill(lastTime: nothingKept) { _ in old }
        pages.renew()
        await pages.fill(lastTime: { _ in kept }) { _ in
            #expect(pages.items.map(\.ratingKey) == ["2"])
            return new
        }
        #expect(pages.items.map(\.ratingKey) == ["2", "3"] && pages.isAnswered)
    }

    @Test func aFailureDoesNotPassOffTheOldOnesAsTheAnswer() async throws {
        let pages = PagedItems(), old = try page(["1"]), new = try page([])
        await pages.fill(lastTime: nothingKept) { _ in old }
        pages.renew()
        await pages.fill(lastTime: nothingKept) { _ in .failure(.transport(operation: "Browse", url: "https://haus", reason: "gone")) }
        #expect(pages.items.isEmpty && pages.total == nil && pages.failure != nil && !pages.isAnswered)
        await pages.fill(lastTime: nothingKept) { _ in new }
        #expect(pages.total == 0 && pages.failure == nil && pages.isAnswered)
    }

    @Test func anAnswerToTheListBeforeIsDropped() async throws {
        let pages = PagedItems(), old = try page(["1"]), late = try page(["9"]), new = try page(["3"])
        await pages.fill(lastTime: nothingKept) { _ in old }
        pages.renew()
        await pages.fill(lastTime: nothingKept) { _ in
            pages.renew()
            return late
        }
        #expect(pages.items.map(\.ratingKey) == ["1"] && pages.isOutdated)
        await pages.fill(lastTime: nothingKept) { _ in new }
        #expect(pages.items.map(\.ratingKey) == ["3"])
    }
}

@Suite("What the menu of a title offers")
struct MediaMenuTests {
    private func item(_ json: String) throws -> MediaItem { try JSONDecoder().decode(MediaItem.self, from: Data(json.utf8)) }

    private func episode() throws -> MediaItem {
        try item(#"{"ratingKey":"203","key":"/k","type":"episode","title":"Pilot","parentRatingKey":"202","grandparentRatingKey":"201","duration":120000,"Media":[{"Part":[{"key":"/p"}]}]}"#)
    }

    @Test func anEpisodeOnACardLeadsToItsShowAndSeason() throws {
        let entries = MediaMenu.entries(for: try episode(), in: .card, .init())
        #expect(entries.contains(.goToShow("201")) && entries.contains(.goToSeason("202")))
        #expect(entries.first == .watchTogether && entries.contains(.mark(.watched)) && entries.contains(.download))
        // Its season's page lists it, so both would lead to where the viewer is.
        let listed = MediaMenu.entries(for: try episode(), in: .inParent, .init())
        #expect(!listed.contains(.goToShow("201")) && !listed.contains(.goToSeason("202")) && !listed.isEmpty)
        #expect(MediaMenu.entries(for: try episode(), in: .chosenInParent, .init()) == [.addToPlaylist, .download])
    }

    @Test func aWatchedSeasonStillHasSomethingToOffer() throws {
        let season = try item(#"{"ratingKey":"202","key":"/k","type":"season","title":"Season 1","parentRatingKey":"201","leafCount":2,"viewedLeafCount":2}"#)
        #expect(MediaMenu.entries(for: season, in: .ownPage, .init()) == [.goToShow("201")])
        #expect(MediaMenu.entries(for: season, in: .inParent, .init()) == [.watchTogether, .mark(.unwatched)])
    }

    @Test func aShowNobodyKnowsHasNoMenuOnItsOwnPage() throws {
        let show = try item(#"{"ratingKey":"201","key":"/k","type":"show","title":"Home Videos","leafCount":2,"viewedLeafCount":0}"#)
        #expect(MediaMenu.entries(for: show, in: .ownPage, .init()).isEmpty)
        var facts = MediaMenu.Facts()
        facts.isOnWatchlist = false
        #expect(MediaMenu.entries(for: show, in: .ownPage, facts) == [.watchlist(isOn: false)])
    }
}

@Suite("Tracks that fold")
struct TrackGroupTests {
    private func file(_ streams: String) throws -> MediaVersion.File {
        let json = #"{"ratingKey":"1","key":"/k","type":"movie","title":"X","Media":[{"Part":[{"key":"/p","Stream":[\#(streams)]}]}]}"#
        return try #require(try JSONDecoder().decode(MediaItem.self, from: Data(json.utf8)).versions.first?.files.first)
    }

    @Test func aKindReadsAsOneLine() throws {
        let subtitles = ["English", "English", "French", "German"].enumerated()
            .map { #"{"id":\#($0 + 10),"streamType":3,"language":"\#($1)"}"# }.joined(separator: ",")
        let groups = try file(#"{"id":1,"streamType":1,"codec":"h264"},{"id":2,"streamType":2,"language":"English"},{"id":3,"streamType":2,"language":"Japanese"},\#(subtitles)"#).groups
        #expect(groups.map(\.kind) == [.video, .audio, .subtitles])
        #expect(groups.map(\.folds) == [false, true, true])
        #expect(groups.dropFirst().map(\.summary) == ["English, Japanese", "3 languages"])
        #expect(groups.last?.tracks.count == 4)
    }

    @Test func tracksWithoutALanguageAreCounted() throws {
        #expect(try file(#"{"id":2,"streamType":2},{"id":3,"streamType":2}"#).groups.map(\.summary) == ["2 tracks"])
    }
}
