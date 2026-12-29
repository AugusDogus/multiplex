import Foundation
import Testing
@testable import MultiplexCore

@Suite("MediaItem watch progress")
struct MediaItemWatchProgressTests {
    private static func decodeItem(_ fields: [String: Any]) throws -> MediaItem {
        var payload: [String: Any] = [
            "ratingKey": "1",
            "key": "/library/metadata/1",
            "type": "movie",
            "title": "Sample",
        ]
        for (key, value) in fields {
            payload[key] = value
        }
        let data = try JSONSerialization.data(withJSONObject: payload)
        return try JSONDecoder().decode(MediaItem.self, from: data)
    }

    @Test func aMenuOffersOneMark() throws {
        func show(watched: Int) throws -> MediaItem { try Self.decodeItem(["type": "show", "leafCount": 10, "viewedLeafCount": watched]) }
        #expect(try [0, 3, 10].map { try show(watched: $0).markOffered(onOwnPage: false) } == [.watched, .watched, .unwatched])
        // Beside its check, the page's menu can still take back a title only begun.
        #expect(try [0, 3, 10].map { try show(watched: $0).markOffered(onOwnPage: true) } == [nil, .unwatched, nil])
        #expect(try Self.decodeItem(["type": "album"]).markOffered(onOwnPage: false) == nil)
    }

    @Test func unwatchedLeafHasNoWatchProgress() throws {
        let movie = try Self.decodeItem(["type": "movie", "duration": 7_200_000])
        #expect(!movie.isWatched)
        #expect(!movie.hasWatchProgress)

        let zeroed = try Self.decodeItem([
            "type": "episode",
            "duration": 2_700_000,
            "viewOffset": 0,
            "viewCount": 0,
        ])
        #expect(!zeroed.isWatched)
        #expect(!zeroed.hasWatchProgress)
    }

    @Test func inProgressLeafHasWatchProgressWhileUnwatched() throws {
        let episode = try Self.decodeItem([
            "type": "episode",
            "duration": 2_700_000,
            "viewOffset": 600_000,
            "viewCount": 0,
        ])
        #expect(!episode.isWatched)
        #expect(episode.hasWatchProgress)
    }

    @Test func fullyWatchedLeafIsWatchedAndHasWatchProgress() throws {
        let movie = try Self.decodeItem([
            "type": "movie",
            "duration": 7_200_000,
            "viewCount": 1,
        ])
        #expect(movie.isWatched)
        #expect(movie.hasWatchProgress)
    }

    @Test func partiallyWatchedShowHasWatchProgressWhileUnwatched() throws {
        let unwatchedShow = try Self.decodeItem([
            "type": "show",
            "leafCount": 10,
            "viewedLeafCount": 0,
        ])
        #expect(!unwatchedShow.isWatched)
        #expect(!unwatchedShow.hasWatchProgress)

        let partialShow = try Self.decodeItem([
            "type": "show",
            "leafCount": 10,
            "viewedLeafCount": 3,
        ])
        #expect(!partialShow.isWatched)
        #expect(partialShow.hasWatchProgress)
    }

    @Test func fullyWatchedShowIsWatchedAndHasWatchProgress() throws {
        let watchedShow = try Self.decodeItem([
            "type": "show",
            "leafCount": 10,
            "viewedLeafCount": 10,
        ])
        #expect(watchedShow.isWatched)
        #expect(watchedShow.hasWatchProgress)
    }

    @Test func playsOnAPartlyWatchedShowDoNotMakeItWatched() throws {
        let show = try Self.decodeItem(["type": "show", "leafCount": 10, "viewedLeafCount": 3, "viewCount": 5])
        #expect(!show.isWatched)
        #expect(show.hasWatchProgress)
    }

    @Test func rewatchInProgressOffersBothActions() throws {
        let movie = try Self.decodeItem(["type": "movie", "duration": 7_200_000, "viewCount": 1, "viewOffset": 60_000])
        #expect(!movie.isWatched)
        #expect(movie.hasWatchProgress)
    }

    @Test func markingLeavesAndContainersSettlesBothActions() throws {
        let items = [
            try Self.decodeItem(["type": "movie", "duration": 7_200_000, "viewOffset": 60_000]),
            try Self.decodeItem(["type": "movie", "viewCount": 2, "viewOffset": 60_000]),
            try Self.decodeItem(["type": "show", "leafCount": 10, "viewedLeafCount": 3, "viewCount": 5]),
            try Self.decodeItem(["type": "season"]),
        ]
        for item in items {
            let watched = item.markingWatched(true)
            #expect(watched.isWatched && watched.progressFraction == nil)
            let unwatched = item.markingWatched(false)
            #expect(!unwatched.isWatched && !unwatched.hasWatchProgress && unwatched.progressFraction == nil)
        }
    }

    @Test func clearingTheResumePointKeepsPlays() throws {
        let rewatch = try Self.decodeItem(["type": "movie", "viewCount": 1, "viewOffset": 60_000])
        #expect(rewatch.clearingResumePoint().isWatched)
        let started = try Self.decodeItem(["type": "movie", "viewOffset": 60_000])
        #expect(!started.clearingResumePoint().hasWatchProgress)
    }

    @Test func onlyVideoAndItsContainersTrackWatchedState() throws {
        let file: [[String: Any]] = [["Part": [["key": "/library/parts/1/file.mkv"]]]]
        #expect(try Self.decodeItem(["type": "movie", "duration": 1_000, "Media": file]).tracksWatchedState)
        #expect(try Self.decodeItem(["type": "show"]).tracksWatchedState)
        for type in ["album", "artist", "track", "photo", "channel"] {
            #expect(try !Self.decodeItem(["type": type, "Media": file]).tracksWatchedState)
        }
    }

    @Test func updatingALibraryItemLeavesTheOthersAlone() throws {
        let section = try JSONDecoder().decode(
            LibrarySection.self,
            from: Data(#"{"key":"1","type":"movie","title":"Movies"}"#.utf8)
        )
        let first = try Self.decodeItem(["ratingKey": "1"])
        let second = try Self.decodeItem(["ratingKey": "2"])
        let library = Library(kind: .movies, section: section, items: [first, second])
        let updated = library.updatingItem("2") { $0.markingWatched(true) }
        #expect(updated.items.map(\.isWatched) == [false, true])
        #expect(library.updatingItem("3") { $0.markingWatched(true) } == library)
    }

    @Test func participantsSummaryFormatsRoomUsers() {
        #expect(WatchTogetherCopy.participantsSummary(for: []) == WatchTogetherCopy.title)
        #expect(WatchTogetherCopy.participantsSummary(for: [RoomUser(id: 1, title: "   ")]) == WatchTogetherCopy.title)
        #expect(WatchTogetherCopy.participantsSummary(for: [RoomUser(id: 1, title: "Augie")]) == "Augie")
        #expect(WatchTogetherCopy.participantsSummary(for: [
            RoomUser(id: 1, title: "Augie"),
            RoomUser(id: 2, title: "Sam"),
        ]) == "Augie and Sam")
        #expect(WatchTogetherCopy.participantsSummary(for: [
            RoomUser(id: 1, title: "Augie"),
            RoomUser(id: 2, title: "Sam"),
            RoomUser(id: 3, title: "Alex"),
        ]) == "Augie and 2 others")
    }
}
