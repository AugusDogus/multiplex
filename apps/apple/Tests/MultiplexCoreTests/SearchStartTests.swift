import Foundation
import Testing
@testable import MultiplexCore

@Suite struct SearchStartTests {
    @Test func theLastFiveSearchesAreKeptNewestFirst() {
        var recent = RecentSearches()
        for words in ["one", "two", "three", "four", "five", "six"] { recent.remember(words, for: "a") }
        #expect(recent.of("a") == ["six", "five", "four", "three", "two"])
    }

    @Test func theSameWordsMoveToTheFront() {
        var recent = RecentSearches()
        for words in ["Top Gun", "blue", "  top gun "] { recent.remember(words, for: "a") }
        #expect(recent.of("a") == ["top gun", "blue"])
        recent.remember("   ", for: "a")
        #expect(recent.of("a") == ["top gun", "blue"])
    }

    @Test func everyProfileHasItsOwn() throws {
        var recent = RecentSearches()
        recent.remember("blue", for: "a")
        recent.remember("green", for: "b")
        recent.remember("red", for: "b")
        recent.forget("green", for: "b")
        #expect(recent.of("a") == ["blue"] && recent.of("b") == ["red"])
        let kept = try JSONDecoder().decode(RecentSearches.self, from: JSONEncoder().encode(recent))
        #expect(kept == recent)
        recent.forgetAll(for: "a")
        #expect(recent.of("a").isEmpty && recent.of("b") == ["red"])
    }

    private func server(_ sections: [LibrarySection]) throws -> ServerLibraries {
        let server = VerifiedServer(
            name: "Haus", machineIdentifier: "m1", uri: try #require(URL(string: "https://haus.example")), accessToken: "t",
            local: true, relay: false, owned: true
        )
        return ServerLibraries(server: server, load: .loaded(sections: sections, hasLiveTV: false))
    }

    @Test func browseOffersPinnedFilmsAndShowsOfThisServer() throws {
        let sections = [
            LibrarySection(key: "1", type: "movie", title: "Movies"), LibrarySection(key: "2", type: "show", title: "TV"),
            LibrarySection(key: "3", type: "artist", title: "Music"), LibrarySection(key: "4", type: "show", title: "Anime"),
            LibrarySection(key: "5", type: "movie", title: "Concerts"),
        ]
        let here = try server(sections)
        let elsewhere = VerifiedServer(
            name: "Attic", machineIdentifier: "m2", uri: here.server.uri, accessToken: "t", local: false, relay: false
        )
        #expect(here.toBrowse(pins: []).map(\.title) == ["Movies", "TV", "Anime"])
        // Music and another server's libraries have no say.
        let others = [PinnedSource(section: sections[2], server: here.server), PinnedSource(section: sections[0], server: elsewhere)]
        #expect(here.toBrowse(pins: others).map(\.title) == ["Movies", "TV", "Anime"])
        let pins = others + [PinnedSource(section: sections[4], server: here.server), PinnedSource(section: sections[1], server: here.server)]
        #expect(here.toBrowse(pins: pins).map(\.title) == ["Concerts", "TV"])
        #expect(ServerLibraries(server: here.server).toBrowse(pins: pins).isEmpty)
    }

    @Test func browseStartsWithTheCategoriesPeopleKnow() {
        func shown(_ titles: [String]) -> [String] {
            titles.map { LibraryCategory(key: "/all?genre=\($0)", title: $0) }.toBrowse().map(\.title)
        }
        #expect(
            shown(["4-Koma manga", "Air force", "Animation", "Angst", "COMEDY", "Drama", "Horror", "Science Fiction", "Zombies", "action"])
                == ["action", "COMEDY", "Drama", "Science Fiction", "Horror", "Animation"]
        )
        #expect(shown(["4-Koma manga", "Air force", "Angst", "Mystery"]) == ["Mystery", "4-Koma manga", "Air force", "Angst"])
        #expect(shown(["Abenteuer", "Familie", "Komödie"]) == ["Abenteuer", "Familie", "Komödie"])
    }

    /// As a real server lists them: folders, each with an address that already draws its picture.
    @Test func aCategoryKeepsItsTintedPicture() throws {
        let row = #"{"key":"/library/sections/1/all?genre=4","title":"Drama","type":"directory","thumb":"/photo/:/transcode?blendColor=2B717E&width=2560&height=1440&url=%2Flibrary%2Fmetadata%2F9%2Fart%2F17"}"#
        let thumb = try #require(try JSONDecoder().decode(LibraryCategory.self, from: Data(row.utf8)).thumb)
        let url = try LibraryClient.imageURL(Fixtures.server, path: thumb, width: 400, height: 225)
        // Ours around it, and every sign of its own kept inside.
        #expect(url.absoluteString.contains(
            "url=%2Fphoto%2F%3A%2Ftranscode%3FblendColor%3D2B717E%26width%3D2560%26height%3D1440%26url%3D%252Flibrary%252Fmetadata%252F9%252Fart%252F17&"
        ))
        let items = URLComponents(url: url, resolvingAgainstBaseURL: false)?.queryItems ?? []
        #expect(items.filter { $0.name == "url" }.map(\.value) == [thumb] && items.filter { $0.name == "width" }.map(\.value) == ["400"])
    }

    @Test(arguments: [(667.0, 190.0), (874.0, 210.0), (1366.0, 330.0), (1080.0, 60.0)])
    func skeletonsRunPastTheBottomEdge(height: Double, row: Double) {
        let rows = Skeletons.rows(filling: height, rowHeight: row)
        #expect(rows >= 4 && Double(rows) * row > height)
    }
}
