import Foundation
import Synchronization
import Testing
@testable import MultiplexCore

/// Answers everything it is asked with the same text, or what `answer` makes of the request.
private struct Answers: HTTPTransport {
    let answer: @Sendable (HTTPRequest) -> String

    func send(_ request: HTTPRequest, operation: String) async throws(PlexError) -> HTTPResponse {
        HTTPResponse(status: 200, body: Data(answer(request).utf8))
    }
}

/// Rows "1", "2" and "3" of one kind, of which "2" has an odd detail. `around` makes the whole answer of them, and `read` lists what is shown.
private struct Listed: Sendable, CustomTestStringConvertible {
    let testDescription: String
    let rows: [String]
    let around: @Sendable (String) -> String
    let read: @Sendable (PlexContext) async throws -> [String]

    init(_ name: String, _ rows: [String], _ around: @escaping @Sendable (String) -> String, _ read: @escaping @Sendable (PlexContext) async throws -> [String]) {
        testDescription = name
        self.rows = rows
        self.around = around
        self.read = read
    }
}

private func inside(_ name: String) -> @Sendable (String) -> String { { #"{"MediaContainer":{"\#(name)":\#($0)}}"# } }

private func title(_ key: String, _ extra: String = "") -> String {
    #"{"ratingKey":"\#(key)","key":"/library/metadata/\#(key)","type":"movie","title":"Title \#(key)"\#(extra)}"#
}

private let titles = [title("1"), title("2", #","year":"soon","rating":null,"leafCount":"many","Genre":null,"Role":[{"role":"Nobody"}]"#), title("3")]

/// Rows of which "2" also has `odd`.
private func rows(_ odd: String, _ row: (String) -> String) -> [String] {
    ["1", "2", "3"].map { "{\(row($0))\($0 == "2" ? odd : "")}" }
}

private func named(_ odd: String = #","thumb":{}"#, common: String = "") -> [String] {
    rows(odd) { #""key":"\#($0)","title":"Name \#($0)"\#(common)"# }
}

private func ofTitles(_ name: String, _ read: @escaping @Sendable (PlexContext) async throws -> [MediaItem]) -> Listed {
    Listed(name, titles, inside("Metadata")) { try await read($0).map(\.ratingKey) }
}

private func ofHub(_ name: String, _ read: @escaping @Sendable (PlexContext) async throws -> [MediaItem]) -> Listed {
    Listed(name, titles, {
        inside("Hub")(#"[{"hubIdentifier":"h","type":{},"title":"Hub","key":7,"Metadata":\#($0)},{"title":{},"Metadata":"none"},7]"#)
    }) { try await read($0).map(\.ratingKey) }
}

private let server = Fixtures.server
private let dvr = DVR(key: "1", epgIdentifier: "epg", lineup: "l", devices: nil)
private func airing(_ key: String, _ extra: String = "") -> String { title(key, #","Media":[{"channelIdentifier":"c\#(key)","beginsAt":1,"endsAt":9\#(extra)}]"#) }

private let lists: [Listed] = [
    Listed("libraries", named(common: #","type":"movie""#), inside("Directory")) { try await LibraryClient.libraries($0, server).map(\.id) },
    ofTitles("seasons") { try await LibraryClient.children($0, server, of: "9") },
    ofTitles("songs") { try await LibraryClient.songs($0, server, by: "9") },
    ofTitles("what somebody is in") {
        try await LibraryClient.titles($0, server, in: JSONDecoder().decode(LibrarySection.self, from: Data(#"{"key":"1","type":"movie","title":"L"}"#.utf8)), ofType: 1, with: "5")
    },
    ofTitles("a collection") { try await LibraryClient.collectionItems($0, server, collection: "9") },
    ofTitles("a playlist") { try await PlaylistClient.items($0, server, playlist: "9") },
    ofTitles("Continue Watching, listed flat") { try await LibraryClient.continueWatching($0, server) },
    ofHub("Continue Watching") { try await LibraryClient.continueWatching($0, server) },
    ofHub("the rows of Home") { try await LibraryClient.homeHubs($0, server).flatMap(\.items) },
    ofHub("the rows of a library") { try await LibraryClient.sectionHubs($0, server, sectionKey: "1").flatMap(\.items) },
    ofHub("related titles") { try await LibraryClient.related($0, server, to: "1").flatMap(\.items) },
    ofHub("search") { try await LibraryClient.search($0, server, query: "x").flatMap(\.items) },
    ofTitles("a library") { try await LibraryClient.browse($0, server, sectionKey: "1", query: LibraryQuery()).items },
    ofTitles("a whole row") { try await LibraryClient.hubPage($0, server, key: "/hubs/x").items },
    Listed("the watchlist", titles, inside("Metadata")) { try await WatchlistClient.all($0, token: "t").map(\.ratingKey) },
    Listed("collections", titles, inside("Metadata")) { try await LibraryClient.collections($0, server, sectionKey: "1").map(\.ratingKey) },
    Listed("playlists", ["1", "2", "3"].map { title($0, #","playlistType":"video","smart":\#($0 == "2" ? #"{},"thumb":7"# : "0")"#) }, inside("Metadata")) {
        try await PlaylistClient.list($0, server).map(\.ratingKey)
    },
    Listed("people that search finds", rows(#","thumb":[]"#) { #""tag":"Name \#($0)","key":"\#($0)""# }, {
        inside("Hub")(#"[{"type":"actor","title":"People","Directory":\#($0)}]"#)
    }) { try await LibraryClient.search($0, server, query: "x").flatMap(\.people).map(\.key) },
    // These have no detail that could be left out.
    Listed("values of a filter", named(#","odd":{}"#), inside("Directory")) {
        try await LibraryClient.values($0, server, of: LibraryFilter(filter: "genre", filterType: "string", key: "/g", title: "Genre")).map(\.key)
    },
    Listed("categories", named(), inside("Directory")) { try await LibraryClient.categories($0, server, sectionKey: "1").map(\.key) },
    Listed("types of a library", named(#","Filter":[7],"Sort":1,"active":"x""#, common: #","type":"movie""#), { inside("Meta")(#"{"Type":\#($0)}"#) }) {
        try await LibraryClient.types($0, server, sectionKey: "1").map(\.key)
    },
    Listed("letters", rows(#","key":{}"#) { #""title":"\#($0)","size":1"# }, inside("Directory")) {
        try await LibraryClient.letters($0, server, sectionKey: "1", query: LibraryQuery()).map(\.title)
    },
    Listed("recorders", rows(#","epgIdentifier":7,"Device":[7]"#) { #""key":"\#($0)","lineup":"l""# }, inside("Dvr")) { try await LibraryClient.dvrs($0, server).map(\.key) },
    Listed("channels", rows(#","vcn":{}"#) { #""id":"\#($0)","title":"Name \#($0)""# }, inside("Channel")) { try await LibraryClient.channels($0, server, dvr: dvr).map(\.id) },
    Listed("the guide", [airing("1"), airing("2", #","onAir":"x""#), airing("3")], inside("Metadata")) {
        try await LibraryClient.guide($0, server, dvr: dvr, from: Date(timeIntervalSince1970: 0), to: Date(timeIntervalSince1970: 10)).map(\.item.ratingKey)
    },
    Listed("rooms", rows(#","startsAt":{},"syncplayPort":"x""#) { #""id":"\#($0)","title":"Room \#($0)","users":[{"id":1,"title":"Me"}]"# }, { #"{"rooms":\#($0)}"# }) {
        try await Together.list($0, session: session).map(\.id)
    },
    Listed("profiles", profiles, { #"{"users":\#($0)}"# }) { try await PlexHomeClient.users($0, token: "t").map { String($0.id) } },
    Listed("profiles, listed bare", profiles, { $0 }) { try await PlexHomeClient.users($0, token: "t").map { String($0.id) } },
    Listed("friends", ["1", "2", "3"].map { #"{"user":{"idRaw":\#($0),"username":"n\#($0)"\#($0 == "2" ? #","avatar":{}"# : "")}}"# }, { #"{"data":{"allFriendsV2":\#($0)}}"# }) {
        try await FriendsClient.communityFriends($0, token: "t").map { String($0.id) }
    },
    Listed("servers", rows(#","product":null,"owned":"x","connections":null"#) { #""name":"S\#($0)","provides":"server","clientIdentifier":"\#($0)""# }, { $0 }) {
        try await Discovery.resources($0, token: "t").map(\.clientIdentifier)
    },
]

private let profiles = rows(#","thumb":{},"admin":7"#) { #""id":\#($0),"uuid":"u\#($0)","title":"Name \#($0)""# }
private let session = PlexSession(user: PlexUser(id: 1, uuid: "u", username: "me", title: "Me", thumb: nil), token: "t")

private func context(_ answer: @escaping @Sendable (HTTPRequest) -> String) -> PlexContext {
    PlexContext(endpoints: .live, identity: Fixtures.identity, transport: Answers(answer: answer))
}

private func isUnreadable(_ error: any Error) -> Bool {
    if case .decoding = error as? PlexError { true } else { false }
}

@Suite("One odd entry in what a server sends")
struct OddEntriesTests {
    @Test(arguments: lists)
    private func neverHidesTheRest(_ list: Listed) async throws {
        let odd = list.rows.prefix(2) + [#"{"odd":true}"#, "7", "null", "[]"] + list.rows.suffix(1)
        #expect(try await list.read(context { _ in list.around("[\(odd.joined(separator: ","))]") }) == ["1", "2", "3"])
    }

    @Test(arguments: lists)
    private func isToldApartFromWhatIsNoSuchList(_ list: Listed) async throws {
        // A hub is itself a row, which may hold nothing that can be shown.
        let isHub = list.around("[]").contains(#""Hub""#)
        for body in isHub ? ["[]", inside("Hub")(#""none""#)] : ["7", list.around(#""none""#), list.around("null")] {
            await #expect("from \(body)", performing: { try await list.read(context { _ in body }) }, throws: isUnreadable)
        }
    }

    @MainActor @Test func theAppOpensWithAnOddServerLibraryAndFilmAmongTheRest() async {
        let ctx = context { request in
            switch request.url.path {
            case "/api/v2/user": #"{"id":1,"uuid":"u","username":"me","title":"Me","thumb":7,"subscription":"none"}"#
            case "/api/v2/resources":
                #"[7,{"name":"No address of its own"},{"name":"Den","product":null,"provides":"server","clientIdentifier":"den","owned":"x","connections":[null,{"uri":"https://den.plex.direct:32400","local":true}]}]"#
            case "/identity": #"{"MediaContainer":{"machineIdentifier":"den","size":"none"}}"#
            case "/library/sections": #"{"MediaContainer":{"Directory":[{"key":"1","type":"movie","title":"Films","art":7},{"key":"2","type":"movie"},null]}}"#
            default: inside("Metadata")("[{},\(titles.joined(separator: ","))]")
            }
        }
        let attempt = await AccountOpener.open(ctx, token: "t", preferred: "den") { _, server, _ async throws(PlexError) in
            let libraries = try await LibraryClient.libraries(ctx, server)
            return (libraries.map(\.section.title), try await LibraryClient.continueWatching(ctx, server).map(\.ratingKey))
        }
        guard case let .opened(account) = attempt else { Issue.record("it did not open: \(attempt)"); return }
        #expect(account.server.name == "Den")
        #expect(account.home.0 == ["Films"] && account.home.1 == ["1", "2", "3"])
    }

    @Test func aServerWithAnOddAddressStillHasItsOthers() async throws {
        let found = try await Discovery.resources(context { _ in
            #"[{"name":"Den","provides":"server","clientIdentifier":"a","connections":[{"address":"x"},{"uri":"https://a.plex.direct","local":true,"port":"many"}]}]"#
        }, token: "t")
        #expect(found.first?.connections.map(\.uri) == ["https://a.plex.direct"])
        #expect(found.first?.connections.first?.local == true)
    }

    @Test func aSharedUsersAnswerThatIsAnotherPageIsAnError() async throws {
        await #expect(performing: { try await FriendsClient.sharedUsers(context { _ in "<html></html>" }, token: "t") }, throws: isUnreadable)
        #expect(try await FriendsClient.sharedUsers(context { _ in #"<MediaContainer size="0"></MediaContainer>"# }, token: "t").friends.isEmpty)
    }

    @Test func inALongListItKeepsItsPlaceAndTheNextPageStartsAfterIt() async throws {
        let ctx = context { _ in #"{"MediaContainer":{"totalSize":9,"Metadata":[\#(title("a")),{"odd":true},\#(title("c"))]}}"# }
        let page = try await LibraryClient.browse(ctx, server, sectionKey: "1", query: LibraryQuery(), start: 3, size: 3)
        #expect(page.rows.map { $0?.ratingKey } == ["a", nil, "c"])
        #expect(page.next == 6 && page.hasMore)
        // Without a total that makes sense, a full page may have another after it.
        let unknown = context { _ in #"{"MediaContainer":{"totalSize":"lots","Metadata":[\#(title("a"))]}}"# }
        for (size, more) in [(1, true), (2, false)] {
            #expect(try await LibraryClient.browse(unknown, server, sectionKey: "1", query: LibraryQuery(), size: size).hasMore == more)
        }
    }

    @MainActor @Test func aLibraryIsScrolledToItsEndPastAWholePageOfThem() async throws {
        let pages = PagedItems()
        var starts: [Int] = []
        let good = { (place: Int) in !(3..<6).contains(place) && place != 7 }
        func page(_ start: Int) async -> Result<LibraryPage, PlexError> {
            starts.append(start)
            let rows = (start..<min(start + 3, 10)).map { good($0) ? try? Fixtures.makeTestItem(ratingKey: "\($0)") : nil }
            return .success(LibraryPage(rows: rows, offset: start, totalSize: 10, asked: 3))
        }
        await pages.loadNext(page)
        await pages.loadNext(page)
        #expect(pages.items.map(\.ratingKey) == ["0", "1", "2", "6", "8"], "a page with nothing to scroll to leads on to the next")
        await pages.loadNext(page)
        #expect(starts == [0, 3, 6, 9])
        #expect(pages.items.map(\.ratingKey) == (0..<10).filter(good).map(String.init))
        starts = []
        await pages.refresh(page)
        #expect(starts == [0, 3, 6, 9] && pages.items.count == 6 && !pages.hasMore)
    }

    @Test func theWatchlistIsReadToItsEndPastThem() async throws {
        let starts = Mutex<[Int]>([])
        let ctx = context { request in
            let items = URLComponents(url: request.url, resolvingAgainstBaseURL: false)?.queryItems
            let start = items?.first { $0.name == "X-Plex-Container-Start" }?.value.flatMap(Int.init) ?? 0
            starts.withLock { $0.append(start) }
            let rows = (start..<min(start + WatchlistClient.pageSize, 60)).map { $0 % 7 == 0 ? "{}" : title("\($0)") }
            return #"{"MediaContainer":{"totalSize":60,"Metadata":[\#(rows.joined(separator: ","))]}}"#
        }
        #expect(try await WatchlistClient.all(ctx, token: "t").map(\.ratingKey) == (0..<60).filter { $0 % 7 != 0 }.map(String.init))
        #expect(starts.withLock { $0 } == [0, 50])
    }

    @Test(arguments: [#"{"id":2}"#, #"{"id":2,"title":null}"#, #"{"id":2,"title":7}"#])
    func somebodyWithoutANameStaysInTheRoomWhichOthersHaveNotLeft(_ nameless: String) async throws {
        let rooms = try await Together.list(context { _ in
            #"{"rooms":[{"id":"r","title":"Film","createdBy":2,"users":[{"id":1,"title":"Me"},\#(nameless)]}]}"#
        }, session: session)
        #expect(rooms.first?.users == [RoomUser(id: 1, title: "Me"), RoomUser(id: 2, title: "Someone")])
    }

    @Test func aTitlesPageOpensAndPlaysWithoutTheDetailsThatMakeNoSense() async throws {
        @Sendable func page(more: String = "", before: String = "", media: String = "", streams: String = "}") -> String {
            title("1", #"""
            ,"Role":[{"tag":"Ana Reyes","role":"Captain"}\#(more)],"Marker":[{"type":"intro","startTimeOffset":0,"endTimeOffset":9}\#(more)],
            "Media":[\#(before){"height":1080\#(media),"Part":[{"id":5,"key":"/p.mkv","Stream":[{"id":7,"streamType":2,"codec":"aac"\#(streams)]}]}]
            """#)
        }
        let good = try await LibraryClient.metadata(context { _ in inside("Metadata")("[\(page())]") }, server, ratingKey: "1")
        #expect(good.playable == .video && good.audioStreams.count == 1)
        let odd = page(more: #",{"role":"Nobody"}"#, before: #"{"odd":true},7,"#, media: #","width":"wide""#, streams: #","channels":"many"},{"streamType":3,"codec":"eia_608"}"#)
        #expect(try await LibraryClient.metadata(context { _ in inside("Metadata")("[{},\(odd)]") }, server, ratingKey: "1") == good)
    }

    @Test func aTitleThatIsGoneIsToldApartFromOneThatCannotBeRead() async throws {
        await #expect(throws: PlexError.itemNotFound(key: "/library/metadata/1", server: server.name)) {
            try await LibraryClient.metadata(context { _ in inside("Metadata")("[]") }, server, ratingKey: "1")
        }
        await #expect(performing: {
            try await LibraryClient.metadata(context { _ in inside("Metadata")(#"[{"title":"No number"}]"#) }, server, ratingKey: "1")
        }, throws: isUnreadable)
    }

    @Test func numbersNoTitleCanHaveDoNotEndTheApp() throws {
        let item = try Lenient.decode(MediaItem.self, from: Data(title(
            "1", #","duration":1e300,"viewOffset":1e200,"rating":"nan","audienceRating":1e99,"childCount":"inf","Media":[{"bitrate":1e300}]"#
        ).utf8))
        #expect(item.placeMs() > 0)
        _ = (item.childCount, item.ratingPercent, MediaFormat.duration(ms: item.duration), MediaFormat.bitrate(kbps: item.media?.first?.bitrate))
    }

    @Test func everyKindOfDetailCanBeOdd() throws {
        struct Kinds: Decodable, Equatable {
            var name: String?, flag: Bool?, small: Float?, large: Double?, whole: Int?, sized: Int32?, long: Int64?, count: UInt?, longCount: UInt64?
            var tags: [String]?, byName: [String: Int]?
        }
        let keys = ["name", "flag", "small", "large", "whole", "sized", "long", "count", "longCount", "tags", "byName"]
        let odd = keys.map { #""\#($0)":\#($0 == "tags" ? #"["a",7,null,"b"]"# : #"[{}]"#)"# }.joined(separator: ",")
        #expect(try Lenient.decode(Kinds.self, from: Data("{\(odd)}".utf8)) == Kinds(tags: ["a", "b"]))
        let good = #""name":"n","flag":true,"small":1.5,"large":2.5,"whole":-3,"sized":4,"long":5,"count":6,"byName":{"a":1}"#
        #expect(try Lenient.decode(Kinds.self, from: Data(#"{\#(good),"longCount":-1,"tags":7}"#.utf8))
            == Kinds(name: "n", flag: true, small: 1.5, large: 2.5, whole: -3, sized: 4, long: 5, count: 6, byName: ["a": 1]))
    }
}
