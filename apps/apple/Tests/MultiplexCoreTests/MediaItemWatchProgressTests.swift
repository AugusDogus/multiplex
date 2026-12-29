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

    @Test func aSongStartsOverAndASpokenBookGoesOnWhereItWasLeft() throws {
        func track(minutes: Int, type: String = "track", at place: Int = 90_000) throws -> MediaItem {
            try Self.decodeItem(["type": type, "duration": minutes * 60_000, "viewOffset": place])
        }
        for minutes in [4, 19] {
            let song = try track(minutes: minutes)
            #expect(song.placeMs() == 0 && song.placeMs(saved: 60_000) == 0)
            #expect(song.progressFraction == nil && song.timeLeft == nil)
        }
        #expect(try Self.decodeItem(["type": "track", "viewOffset": 90_000]).placeMs() == 0, "one of unknown length is a song")
        let book = try track(minutes: 20, at: 600_000)
        #expect(book.placeMs() == 600_000 && book.placeMs(saved: 60_000) == 60_000)
        #expect(book.progressFraction == 0.5 && book.timeLeft == "10m left")
        #expect(try track(minutes: 4, type: "movie").placeMs() == 90_000)
    }

    @Test func anAlbumPlaysFromItsFirstSongOrFromTheChapterABookIsAt() throws {
        func album(minutes: Int, places: [Int]) throws -> PlayList {
            PlayList(try places.enumerated().map { offset, place in
                try Self.decodeItem([
                    "ratingKey": String(offset), "type": "track", "duration": minutes * 60_000, "viewOffset": place,
                    "Media": [["Part": [["key": "/library/parts/1/file.mp3"]]]],
                ])
            })
        }
        #expect(try album(minutes: 4, places: [0, 60_000]).first?.ratingKey == "0")
        #expect(try album(minutes: 40, places: [0, 60_000]).first?.ratingKey == "1")
        #expect(try album(minutes: 40, places: [0, 0]).first?.ratingKey == "0")

        #expect(try album(minutes: 40, places: [0, 60_000]).playVerb == "Resume")
        #expect(try album(minutes: 40, places: [0, 0]).playVerb == "Play")
        #expect(try album(minutes: 4, places: [60_000, 0]).playVerb == "Play", "a song starts over")
        #expect(PlayList([]).playVerb == "Play", "nothing has loaded yet")
    }

    @Test func aBookIsNotCountedInSongs() throws {
        func tracks(_ minutes: Int...) throws -> PlayList {
            PlayList(try minutes.map { try Self.decodeItem(["type": "track", "duration": $0 * 60_000]) })
        }
        #expect(try tracks(31 * 60 + 18).summary == "31h 18m")
        #expect(try tracks(40, 50).summary == "1h 30m")
        #expect(try tracks(4, 40).summary == "2 songs · 44m", "a long song among short ones")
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
