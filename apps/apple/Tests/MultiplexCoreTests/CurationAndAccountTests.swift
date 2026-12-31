import Foundation
import Testing
@testable import MultiplexCore

/// Lock-protected state shared by stateful fake routes, for round-trip mutation tests.
private final class LockedState<Value: Sendable>: @unchecked Sendable {
    private let lock = NSLock()
    private var value: Value

    init(_ value: Value) {
        self.value = value
    }

    func with<R>(_ body: (inout Value) -> R) -> R {
        lock.lock()
        defer { lock.unlock() }
        return body(&value)
    }
}

private func query(_ url: URL) -> [String: String] {
    let items = URLComponents(url: url, resolvingAgainstBaseURL: false)?.queryItems ?? []
    return Dictionary(items.map { ($0.name, $0.value ?? "") }, uniquingKeysWith: { _, last in last })
}

private func json(_ object: Any, status: Int = 200) -> HTTPResponse {
    let data = (try? JSONSerialization.data(withJSONObject: object)) ?? Data()
    return HTTPResponse(status: status, body: data)
}

private func metadataItem(_ ratingKey: String, title: String, type: String = "movie") -> [String: Any] {
    ["ratingKey": ratingKey, "key": "/library/metadata/\(ratingKey)", "guid": "plex://\(type)/\(ratingKey)", "type": type, "title": title]
}

private let pms = "10-0-0-2.abc.plex.direct"

private func liveContext(_ http: FakeHTTP) -> PlexContext {
    PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
}

private func expectHTTPStatus(_ expected: Int, _ work: () async throws(PlexError) -> Void) async {
    do throws(PlexError) {
        try await work()
        Issue.record("expected HTTP \(expected)")
    } catch let .httpStatus(_, _, status) {
        #expect(status == expected)
    } catch {
        Issue.record("unexpected \(error)")
    }
}

private func expectDecoding(_ work: () async throws(PlexError) -> Void) async {
    do throws(PlexError) {
        try await work()
        Issue.record("expected a decoding error")
    } catch .decoding {
    } catch {
        Issue.record("unexpected \(error)")
    }
}

private func expectEncoding(_ work: () async throws(PlexError) -> Void) async {
    do throws(PlexError) {
        try await work()
        Issue.record("expected an encoding error")
    } catch .encoding {
    } catch {
        Issue.record("unexpected \(error)")
    }
}

@Suite("Continue Watching removal and section hubs")
struct ContinueWatchingAndHubTests {
    @Test func removeFromContinueWatchingRoundTrips() async throws {
        let resuming = LockedState<Set<String>>(["101", "102"])
        let http = FakeHTTP([
            "\(pms)/hubs/continueWatching": { _ in
                let keys = resuming.with { $0.sorted() }
                return json(["MediaContainer": ["Metadata": keys.map { metadataItem($0, title: "Item \($0)") }]])
            },
            "\(pms)/actions/removeFromContinueWatching": { request in
                guard request.method == .put, let key = query(request.url)["ratingKey"] else {
                    return HTTPResponse(status: 400, body: Data())
                }
                let removed = resuming.with { $0.remove(key) != nil }
                return HTTPResponse(status: removed ? 200 : 404, body: Data())
            },
        ])
        let ctx = liveContext(http)
        #expect(try await LibraryClient.continueWatching(ctx, Fixtures.server).map(\.ratingKey) == ["101", "102"])

        try await LibraryClient.removeFromContinueWatching(ctx, Fixtures.server, ratingKey: "101")
        #expect(try await LibraryClient.continueWatching(ctx, Fixtures.server).map(\.ratingKey) == ["102"])

        let put = try #require(await http.requests.first { $0.method == .put })
        #expect(put.url.path == "/actions/removeFromContinueWatching")
        #expect(query(put.url) == ["ratingKey": "101"])
        #expect(put.headers["X-Plex-Token"] == "server-token")

        await expectHTTPStatus(404) { () async throws(PlexError) in
            try await LibraryClient.removeFromContinueWatching(ctx, Fixtures.server, ratingKey: "101")
        }
    }

    @Test func sectionHubsDecodeAndDropEmptyHubs() async throws {
        let http = FakeHTTP([
            "\(pms)/hubs/sections/1": FakeHTTP.json(#"""
            {"MediaContainer":{"size":3,"Hub":[
              {"hubIdentifier":"movie.inprogress.1","type":"movie","title":"Continue Watching","size":1,
               "Metadata":[{"ratingKey":"101","key":"/library/metadata/101","type":"movie","title":"First Light","viewOffset":5000}]},
              {"hubIdentifier":"movie.empty.1","type":"movie","title":"Nothing Here","size":0},
              {"hubIdentifier":"movie.recentlyadded.1","type":"movie","title":"Recently Added in Movies","size":2,
               "Metadata":[{"ratingKey":"102","key":"/library/metadata/102","type":"movie","title":"Afterglow"},
                           {"ratingKey":"101","key":"/library/metadata/101","type":"movie","title":"First Light"}]}
            ]}}
            """#),
        ])
        let hubs = try await LibraryClient.sectionHubs(liveContext(http), Fixtures.server, sectionKey: "1", count: 5)
        #expect(hubs.map(\.id) == ["movie.inprogress.1", "movie.recentlyadded.1"])
        #expect(hubs.map(\.title) == ["Continue Watching", "Recently Added in Movies"])
        #expect(hubs.last?.items.map(\.ratingKey) == ["102", "101"])
        #expect(hubs.first?.kind == .movies)
        let request = try #require(await http.requests.first)
        #expect(query(request.url) == ["count": "5"])
        #expect(request.headers["X-Plex-Token"] == "server-token")
    }

    @Test func sectionHubsHandleMissingAndMalformedHubs() async throws {
        let empty = FakeHTTP(["\(pms)/hubs/sections/2": FakeHTTP.json(#"{"MediaContainer":{"size":0}}"#)])
        #expect(try await LibraryClient.sectionHubs(liveContext(empty), Fixtures.server, sectionKey: "2").isEmpty)
        #expect(query(try #require(await empty.requests.first).url)["count"] == "12")

        let malformed = FakeHTTP(["\(pms)/hubs/sections/2": FakeHTTP.json(#"{"MediaContainer":{"Hub":{"type":"show"}}}"#)])
        await expectDecoding { () async throws(PlexError) in
            _ = try await LibraryClient.sectionHubs(liveContext(malformed), Fixtures.server, sectionKey: "2")
        }

        let missing = FakeHTTP(["\(pms)/hubs/sections/9": FakeHTTP.json(#"{"error":"Unknown library section."}"#, status: 404)])
        await expectHTTPStatus(404) { () async throws(PlexError) in
            _ = try await LibraryClient.sectionHubs(liveContext(missing), Fixtures.server, sectionKey: "9")
        }
    }
}

@Suite("Collections")
struct CollectionTests {
    @Test func collectionsAndChildrenDecode() async throws {
        let http = FakeHTTP([
            "\(pms)/library/sections/1/collections": FakeHTTP.json(#"""
            {"MediaContainer":{"totalSize":2,"offset":0,"size":2,"Metadata":[
              {"ratingKey":"901","key":"/library/collections/901/children","type":"collection","title":"Sci-Fi Classics","thumb":"/fixtures/still.png","childCount":2},
              {"ratingKey":"902","key":"/library/collections/902/children","type":"collection","title":"Noir","childCount":"7"}
            ]}}
            """#),
            "\(pms)/library/collections/901/children": FakeHTTP.json(#"""
            {"MediaContainer":{"size":2,"Metadata":[
              {"ratingKey":"101","key":"/library/metadata/101","guid":"plex://movie/101","type":"movie","title":"First Light"},
              {"ratingKey":"102","key":"/library/metadata/102","type":"movie","title":"Afterglow"}
            ]}}
            """#),
        ])
        let ctx = liveContext(http)
        let collections = try await LibraryClient.collections(ctx, Fixtures.server, sectionKey: "1")
        #expect(collections.map(\.title) == ["Sci-Fi Classics", "Noir"])
        #expect(collections.map(\.childCount) == [2, 7])
        #expect(collections.first?.thumb == "/fixtures/still.png")

        let children = try await LibraryClient.collectionItems(ctx, Fixtures.server, collection: "901")
        #expect(children.map(\.ratingKey) == ["101", "102"])
        #expect(children.first?.guid == "plex://movie/101")
        #expect(children.last?.guid == nil)
        let requests = await http.requests
        #expect(requests.allSatisfy { $0.method == .get && $0.headers["X-Plex-Token"] == "server-token" })
    }

    @Test func collectionsHandleEmptyMalformedAndMissing() async throws {
        let empty = FakeHTTP(["\(pms)/library/sections/4/collections": FakeHTTP.json(#"{"MediaContainer":{"size":0}}"#)])
        #expect(try await LibraryClient.collections(liveContext(empty), Fixtures.server, sectionKey: "4").isEmpty)

        let malformed = FakeHTTP(["\(pms)/library/sections/4/collections": FakeHTTP.json(#"{"MediaContainer":{"Metadata":{"ratingKey":"901"}}}"#)])
        await expectDecoding { () async throws(PlexError) in
            _ = try await LibraryClient.collections(liveContext(malformed), Fixtures.server, sectionKey: "4")
        }

        let missing = FakeHTTP(["\(pms)/library/collections/999/children": FakeHTTP.json(#"{"error":"Unknown collection."}"#, status: 404)])
        await expectHTTPStatus(404) { () async throws(PlexError) in
            _ = try await LibraryClient.collectionItems(liveContext(missing), Fixtures.server, collection: "999")
        }
    }
}

@Suite("Playlists")
struct PlaylistTests {
    struct StoredPlaylist: Sendable {
        var ratingKey: String
        var title: String
        var kind: String
        var itemKeys: [String]
    }

    /// Stateful PMS playlist fake mirroring `packages/emulate`.
    private static func playlistServer(_ state: LockedState<[StoredPlaylist]>) -> FakeHTTP {
        @Sendable func serialize(_ pl: StoredPlaylist) -> [String: Any] {
            [
                "ratingKey": pl.ratingKey, "key": "/playlists/\(pl.ratingKey)/items", "type": "playlist",
                "title": pl.title, "playlistType": pl.kind, "smart": false, "leafCount": pl.itemKeys.count,
                "duration": 0,
            ]
        }
        @Sendable func keys(fromURI uri: String?) -> [String] {
            guard let uri, let range = uri.range(of: "/library/metadata/") else { return [] }
            return uri[range.upperBound...].split(separator: ",").map(String.init)
        }
        @Sendable func playlistKey(_ path: String) -> String? {
            let parts = path.split(separator: "/")
            return parts.count >= 2 && parts[0] == "playlists" ? String(parts[1]) : nil
        }
        let list: FakeHTTP.Route = { request in
            let q = query(request.url)
            switch request.method {
            case .post:
                guard let title = q["title"], let kind = q["type"], q["smart"] == "0" else {
                    return HTTPResponse(status: 400, body: Data())
                }
                let created = state.with { stored -> StoredPlaylist in
                    let next = StoredPlaylist(ratingKey: String(802 + stored.count), title: title, kind: kind, itemKeys: keys(fromURI: q["uri"]))
                    stored.append(next)
                    return next
                }
                return json(["MediaContainer": ["size": 1, "Metadata": [serialize(created)]]])
            default:
                let wanted = q["sectionID"].map { $0 == "4" ? "audio" : "video" }
                let entries = state.with { $0 }.filter { wanted == nil || $0.kind == wanted }.map(serialize)
                return json(["MediaContainer": ["size": entries.count, "Metadata": entries]])
            }
        }
        let items: FakeHTTP.Route = { request in
            guard let key = playlistKey(request.url.path) else { return HTTPResponse(status: 404, body: Data()) }
            switch request.method {
            case .put:
                let added = keys(fromURI: query(request.url)["uri"])
                let found = state.with { stored -> Bool in
                    guard let index = stored.firstIndex(where: { $0.ratingKey == key }) else { return false }
                    for k in added where !stored[index].itemKeys.contains(k) { stored[index].itemKeys.append(k) }
                    return true
                }
                return HTTPResponse(status: found ? 200 : 404, body: Data(#"{"MediaContainer":{"leafCountAdded":1}}"#.utf8))
            default:
                guard let pl = state.with({ $0.first { $0.ratingKey == key } }) else {
                    return HTTPResponse(status: 404, body: Data())
                }
                return json(["MediaContainer": ["Metadata": pl.itemKeys.map { metadataItem($0, title: "Item \($0)") }]])
            }
        }
        let one: FakeHTTP.Route = { request in
            guard request.method == .delete, let key = playlistKey(request.url.path) else {
                return HTTPResponse(status: 405, body: Data())
            }
            let removed = state.with { stored -> Bool in
                guard let index = stored.firstIndex(where: { $0.ratingKey == key }) else { return false }
                stored.remove(at: index)
                return true
            }
            return HTTPResponse(status: removed ? 200 : 404, body: Data())
        }
        var routes: [String: FakeHTTP.Route] = ["\(pms)/playlists": list]
        for key in 801...805 {
            routes["\(pms)/playlists/\(key)/items"] = items
            routes["\(pms)/playlists/\(key)"] = one
        }
        return FakeHTTP(routes)
    }

    @Test func itemURINamesTheVerifiedServer() {
        #expect(
            PlaylistClient.itemURI(Fixtures.server, ratingKeys: ["101", "102"])
                == "server://machine-1/com.plexapp.plugins.library/library/metadata/101,102"
        )
    }

    @Test func playlistsRoundTripCreateAddListAndDelete() async throws {
        let state = LockedState([StoredPlaylist(ratingKey: "801", title: "Friday Night", kind: "video", itemKeys: ["101", "102"])])
        let http = Self.playlistServer(state)
        let ctx = liveContext(http)
        let server = Fixtures.server

        let initial = try await PlaylistClient.list(ctx, server)
        #expect(initial.map(\.title) == ["Friday Night"])
        #expect(initial.first?.kind == .video)
        #expect(initial.first?.leafCount == 2)
        #expect(initial.first?.smart == false)
        #expect(try await PlaylistClient.items(ctx, server, playlist: "801").map(\.ratingKey) == ["101", "102"])

        let created = try await PlaylistClient.create(ctx, server, title: "  Road Trip & Co  ", kind: .audio, ratingKeys: ["401"])
        #expect(created.ratingKey == "803")
        #expect(created.title == "Road Trip & Co")
        #expect(created.kind == .audio)
        let post = try #require(await http.requests.first { $0.method == .post })
        #expect(post.url.path == "/playlists")
        #expect(query(post.url) == [
            "type": "audio",
            "title": "Road Trip & Co",
            "smart": "0",
            "uri": "server://machine-1/com.plexapp.plugins.library/library/metadata/401",
        ])
        #expect(post.url.absoluteString.contains("title=Road%20Trip%20%26%20Co"))

        try await PlaylistClient.add(ctx, server, playlist: "803", ratingKeys: ["402", "401"])
        #expect(try await PlaylistClient.items(ctx, server, playlist: "803").map(\.ratingKey) == ["401", "402"])
        let put = try #require(await http.requests.first { $0.method == .put })
        #expect(put.url.path == "/playlists/803/items")
        #expect(query(put.url)["uri"] == "server://machine-1/com.plexapp.plugins.library/library/metadata/402,401")

        #expect(try await PlaylistClient.list(ctx, server, sectionID: "4").map(\.title) == ["Road Trip & Co"])
        let sectioned = try #require(await http.requests.last)
        #expect(query(sectioned.url) == ["sectionID": "4"])

        try await PlaylistClient.delete(ctx, server, playlist: "803")
        #expect(try await PlaylistClient.list(ctx, server).map(\.ratingKey) == ["801"])
        #expect(await http.requests.contains { $0.method == .delete && $0.url.path == "/playlists/803" })
        #expect(await http.requests.allSatisfy { $0.headers["X-Plex-Token"] == "server-token" })

        await expectHTTPStatus(404) { () async throws(PlexError) in
            try await PlaylistClient.delete(ctx, server, playlist: "803")
        }
    }

    private static func entries(_ ids: [Int?]) throws -> [MediaItem] {
        try ids.enumerated().map { place, id in
            var item: [String: Any] = ["ratingKey": "\(100 + place)", "key": "/library/metadata/\(100 + place)", "type": "movie", "title": "Film \(place)"]
            item["playlistItemID"] = id
            return try JSONDecoder().decode(MediaItem.self, from: JSONSerialization.data(withJSONObject: item))
        }
    }

    @Test func aLibraryListsThePlaylistsOfItsKind() {
        func playlist(_ key: String, _ kind: PlexPlaylist.Kind, _ count: Int) -> PlexPlaylist {
            PlexPlaylist(ratingKey: key, key: "/playlists/\(key)/items", title: key, kind: kind, leafCount: count)
        }
        let all = [playlist("Friday", .video, 7), playlist("Run", .audio, 30), playlist("Trip", .photo, 4), playlist("Winter", .video, 1)]
        func listed(_ type: String) -> [PlexPlaylist] { PlexPlaylist.listed(inSectionType: type, of: all) }
        #expect(listed("movie").map(\.title) == ["Friday", "Winter"])
        #expect(listed("movie").map(\.leafCount) == [7, 1])
        #expect(listed("show") == listed("movie"))
        #expect(listed("artist").map(\.title) == ["Run"])
        #expect(listed("photo").map(\.title) == ["Trip"])
        #expect(listed("other").isEmpty)
    }

    @Test func movesAnEntryBehindTheOneAboveItsNewPlace() throws {
        let items = try Self.entries([1, 2, 3, 4])
        func move(_ index: Int, _ gap: Int) -> PlaylistMove? { PlaylistMove(items, from: index, toGap: gap) }

        let down = try #require(move(0, 3))
        #expect(down.id == 1 && down.after == 3)
        #expect(down.items.map(\.playlistItemID) == [2, 3, 1, 4])
        let up = try #require(move(3, 1))
        #expect(up.id == 4 && up.after == 1)
        #expect(up.items.map(\.playlistItemID) == [1, 4, 2, 3])
        let first = try #require(move(2, 0))
        #expect(first.after == nil)
        #expect(first.items.map(\.playlistItemID) == [3, 1, 2, 4])
        #expect(move(0, 4)?.after == 4)
        // Let go of where it was.
        #expect(move(1, 1) == nil && move(1, 2) == nil)
        #expect(move(4, 0) == nil && move(0, 5) == nil)
    }

    @Test func entriesWithoutNumbersStayWhereTheyAre() throws {
        let items = try Self.entries([1, nil, 3])
        #expect(PlaylistMove(items, from: 1, toGap: 0) == nil)
        #expect(PlaylistMove(items, from: 0, toGap: 2) == nil)
        #expect(PlaylistMove(items, from: 2, toGap: 0)?.id == 3)
    }

    @Test func movingAndRemovingNameTheEntryAndNotTheTitle() async throws {
        let ok: FakeHTTP.Route = { _ in HTTPResponse(status: 200, body: Data()) }
        let http = FakeHTTP([
            "\(pms)/playlists/801/items/3/move": ok, "\(pms)/playlists/801/items/1/move": ok, "\(pms)/playlists/801/items/2": ok,
        ])
        let ctx = liveContext(http)
        let items = try Self.entries([1, 2, 3])
        try await PlaylistClient.move(ctx, Fixtures.server, playlist: "801", #require(PlaylistMove(items, from: 2, toGap: 0)))
        try await PlaylistClient.move(ctx, Fixtures.server, playlist: "801", #require(PlaylistMove(items, from: 0, toGap: 2)))
        try await PlaylistClient.remove(ctx, Fixtures.server, playlist: "801", item: 2)
        let sent = await http.requests
        #expect(sent.map(\.method) == [.put, .put, .delete])
        #expect(sent.map { query($0.url) } == [[:], ["after": "2"], [:]])
    }

    @Test func playlistAndDownloadLinesSayWhatThereIs() throws {
        func item(_ json: String) throws -> MediaItem { try JSONDecoder().decode(MediaItem.self, from: Data(json.utf8)) }
        let film = try item(#"{"ratingKey":"1","key":"/1","type":"movie","title":"Sintel","year":2010,"duration":888000,"viewOffset":300000}"#)
        #expect(film.playlistLine(withLength: true) == "2010 · 15m · 10m left")
        #expect(film.playlistLine(withLength: false) == "2010 · 10m left")
        #expect(film.downloadLine(byteCount: 147_000_000).hasPrefix("2010 · 147"))
        let episode = try item(#"{"ratingKey":"2","key":"/2","type":"episode","title":"Pilot","grandparentTitle":"Orbit","parentIndex":1,"index":2,"year":2024,"duration":60000}"#)
        #expect(episode.playlistLine(withLength: true) == "Orbit · S1 · E2 · 1m")
        #expect(episode.downloadLine(byteCount: 5_000_000).hasPrefix("S1 · E2 · 5"))
        let bare = try item(#"{"ratingKey":"3","key":"/3","type":"movie","title":"Bare"}"#)
        #expect(bare.playlistLine(withLength: true).isEmpty)
    }

    @Test func onlyAMosaicBehindAPageIsBlurred() throws {
        func blur(_ path: String, isBackground: Bool) throws -> String? {
            query(try LibraryClient.imageURL(Fixtures.server, path: path, width: 1920, height: 1080, isBackground: isBackground))["blur"]
        }
        let mosaics = ["/playlists/801/composite/1700000000", "/library/sections/1/composite/1700000000", "/library/collections/9/composite/1700000000"]
        for mosaic in mosaics {
            #expect(try blur(mosaic, isBackground: true) == "100")
            // As a cover or on a tile it is what there is to see.
            #expect(try blur(mosaic, isBackground: false) == nil)
        }
        #expect(try blur("/library/metadata/102/art/1700000000", isBackground: true) == nil)
        // The two must not stand in for each other on the device.
        let sharp = try LibraryClient.imageURL(Fixtures.server, path: mosaics[0], width: 10, height: 10)
        let soft = try LibraryClient.imageURL(Fixtures.server, path: mosaics[0], width: 10, height: 10, isBackground: true)
        #expect(StableName.picture(sharp) != StableName.picture(soft))
    }

    @Test func aLibraryPrefersItsOwnArtToPlexsStockPicture() {
        func path(_ art: String?, _ composite: String?) -> String? {
            LibrarySection(key: "1", type: "movie", title: "Movies", art: art, composite: composite).picturePath
        }
        let stock = "/:/resources/movie-fanart.jpg"
        #expect(path("/library/sections/1/art/1", "/c") == "/library/sections/1/art/1")
        #expect(path(stock, "/c") == "/c")
        #expect(path(stock, nil) == stock)
        #expect(path(nil, nil) == nil)
    }

    @Test func aLibraryListedWithoutAPictureHasItsMosaic() throws {
        func path(_ more: String) throws -> String? {
            try JSONDecoder().decode(LibrarySection.self, from: Data(#"{"key":"1","type":"movie","title":"Movies"\#(more)}"#.utf8)).picturePath
        }
        let mosaic = "/library/sections/1/composite/1767200000"
        #expect(try path(#","updatedAt":1767200000"#) == mosaic)
        #expect(try path(#","updatedAt":"1767200000""#) == mosaic)
        #expect(try path(#","updatedAt":1767200000,"art":"/:/resources/movie-fanart.jpg""#) == mosaic)
        #expect(try path(#","updatedAt":1767200000,"art":"/library/sections/1/art/5""#) == "/library/sections/1/art/5")
        #expect(try path(#","updatedAt":1767200000,"composite":"/library/sections/1/composite/9""#) == "/library/sections/1/composite/9")
        // One odd detail costs the picture, not the library.
        #expect(try path(#","updatedAt":{}"#) == nil)
        #expect(try path("") == nil)
    }

    @Test func invalidPlaylistWritesSendNothing() async throws {
        let http = FakeHTTP([:])
        let ctx = liveContext(http)
        await expectEncoding { () async throws(PlexError) in
            _ = try await PlaylistClient.create(ctx, Fixtures.server, title: "   ", kind: .video, ratingKeys: ["101"])
        }
        await expectEncoding { () async throws(PlexError) in
            _ = try await PlaylistClient.create(ctx, Fixtures.server, title: "Empty", kind: .video, ratingKeys: [])
        }
        await expectEncoding { () async throws(PlexError) in
            try await PlaylistClient.add(ctx, Fixtures.server, playlist: "801", ratingKeys: [])
        }
        #expect(await http.requests.isEmpty)
    }

    @Test func malformedPlaylistResponsesFailAsDecodingErrors() async throws {
        let unknownKind = FakeHTTP(["\(pms)/playlists": FakeHTTP.json(#"""
        {"MediaContainer":{"Metadata":[{"ratingKey":"801","key":"/playlists/801/items","title":"Odd","playlistType":"hologram"}]}}
        """#)])
        #expect(try await PlaylistClient.list(liveContext(unknownKind), Fixtures.server).isEmpty, "a playlist of no known kind cannot be opened")
        let noList = FakeHTTP(["\(pms)/playlists": FakeHTTP.json(#"{"MediaContainer":{"Metadata":"none"}}"#)])
        await expectDecoding { () async throws(PlexError) in
            _ = try await PlaylistClient.list(liveContext(noList), Fixtures.server)
        }

        let noCreated = FakeHTTP(["\(pms)/playlists": FakeHTTP.json(#"{"MediaContainer":{"size":0}}"#)])
        await expectDecoding { () async throws(PlexError) in
            _ = try await PlaylistClient.create(liveContext(noCreated), Fixtures.server, title: "New", kind: .video, ratingKeys: ["101"])
        }

        let flexible = FakeHTTP(["\(pms)/playlists": FakeHTTP.json(#"""
        {"MediaContainer":{"Metadata":[{"ratingKey":"805","key":"/playlists/805/items","title":"Smart","playlistType":"photo","smart":"1","leafCount":"12"}]}}
        """#)])
        let decoded = try #require(try await PlaylistClient.list(liveContext(flexible), Fixtures.server).first)
        #expect(decoded.smart && decoded.leafCount == 12 && decoded.kind == .photo)
    }

    @Test func playlistKindFollowsPlayableItems() throws {
        #expect(PlexPlaylist.kind(for: try Fixtures.item(type: "movie", container: "mp4")) == .video)
        #expect(PlexPlaylist.kind(for: try Fixtures.item(type: "track", container: "flac")) == .audio)
        #expect(PlexPlaylist.kind(for: try Fixtures.item(type: "photo", container: "jpeg")) == .photo)
        let show = try JSONDecoder().decode(MediaItem.self, from: Data(#"{"ratingKey":"2","key":"/library/metadata/2/children","type":"show","title":"Silo"}"#.utf8))
        #expect(PlexPlaylist.kind(for: show) == nil)
    }
}

@Suite("Discover Watchlist")
struct WatchlistTests {
    static let watchlistJSON = #"""
    {"MediaContainer":{"librarySectionID":"watchlist","identifier":"tv.plex.provider.discover","offset":0,"totalSize":1,"size":1,
     "Metadata":[{"ratingKey":"5d776b59ad5437001f79c6f8","guid":"plex://movie/5d776b59ad5437001f79c6f8","type":"movie","title":"Afterglow","year":2025,"thumb":"https://metadata-static.plex.tv/a.jpg"}]}}
    """#

    @Test func liveWatchlistTalksToDiscoverWithTheAccountToken() async throws {
        let http = FakeHTTP([
            "discover.provider.plex.tv/library/sections/watchlist/all": FakeHTTP.json(Self.watchlistJSON),
        ])
        let items = try await WatchlistClient.list(liveContext(http), token: "user-token")
        #expect(items.map(\.title) == ["Afterglow"])
        #expect(items.first?.year == 2025)
        #expect(items.first?.guid == "plex://movie/5d776b59ad5437001f79c6f8")
        let request = try #require(await http.requests.first)
        #expect(request.url.scheme == "https")
        #expect(query(request.url) == ["X-Plex-Container-Start": "0", "X-Plex-Container-Size": "50"])
        #expect(request.headers["X-Plex-Token"] == "user-token")
    }

    @Test func emulatorWatchlistRoundTripsAddAndRemove() async throws {
        let origin = try #require(URL(string: "http://127.0.0.1:32401"))
        let endpoints = try Endpoints.emulator(origin: origin)
        #expect(endpoints.discover == origin)
        #expect(endpoints.community.absoluteString == "http://127.0.0.1:32401/community/api")
        let list = LockedState<[String]>(["102"])
        let mutate: FakeHTTP.Route = { request in
            guard request.method == .put, let key = query(request.url)["ratingKey"], !key.isEmpty else {
                return HTTPResponse(status: 400, body: Data())
            }
            list.with { keys in
                if request.url.path.hasSuffix("addToWatchlist") {
                    if !keys.contains(key) { keys.insert(key, at: 0) }
                } else {
                    keys.removeAll { $0 == key }
                }
            }
            return HTTPResponse(status: 200, body: Data())
        }
        let http = FakeHTTP([
            "127.0.0.1/library/sections/watchlist/all": { _ in
                json(["MediaContainer": ["Metadata": list.with { $0 }.map { ["ratingKey": $0, "guid": "plex://movie/\($0)", "type": "movie", "title": "Title \($0)"] }]])
            },
            "127.0.0.1/actions/addToWatchlist": mutate,
            "127.0.0.1/actions/removeFromWatchlist": mutate,
        ])
        let ctx = PlexContext(endpoints: endpoints, identity: Fixtures.identity, transport: http)
        #expect(try await WatchlistClient.list(ctx, token: "tok").map(\.ratingKey) == ["102"])
        try await WatchlistClient.add(ctx, token: "tok", ratingKey: "101")
        #expect(try await WatchlistClient.list(ctx, token: "tok").map(\.ratingKey) == ["101", "102"])
        try await WatchlistClient.remove(ctx, token: "tok", ratingKey: "101")
        #expect(try await WatchlistClient.list(ctx, token: "tok").map(\.ratingKey) == ["102"])
        let puts = await http.requests.filter { $0.method == .put }
        #expect(puts.map(\.url.path) == ["/actions/addToWatchlist", "/actions/removeFromWatchlist"])
        #expect(puts.allSatisfy { query($0.url) == ["ratingKey": "101"] && $0.headers["X-Plex-Token"] == "tok" })
    }

    /// Discover pages of `pageSize` titles out of `total`, honouring the requested window.
    static func pagedDiscover(total: Int) -> FakeHTTP {
        FakeHTTP(["discover.provider.plex.tv/library/sections/watchlist/all": { request in
            let start = Int(query(request.url)["X-Plex-Container-Start"] ?? "") ?? -1
            let size = Int(query(request.url)["X-Plex-Container-Size"] ?? "") ?? -1
            let keys = start >= 0 && size > 0 ? Array((0..<total).dropFirst(start).prefix(size)) : []
            return json(["MediaContainer": [
                "offset": start, "size": keys.count, "totalSize": total,
                "Metadata": keys.map { ["ratingKey": "k\($0)", "guid": "plex://movie/k\($0)", "type": "movie", "title": "Title \($0)"] },
            ]])
        }])
    }

    @Test func allPagesThroughTheWatchlistUntilTotalSize() async throws {
        let http = Self.pagedDiscover(total: 123)
        let items = try await WatchlistClient.all(liveContext(http), token: "user-token")
        #expect(items.map(\.ratingKey) == (0..<123).map { "k\($0)" })
        let windows = await http.requests.map { query($0.url) }
        #expect(windows == [0, 50, 100].map { ["X-Plex-Container-Start": String($0), "X-Plex-Container-Size": "50"] })
    }

    @Test func allStopsAtTenPagesAndOnASinglePageWithoutTotalSize() async throws {
        let huge = Self.pagedDiscover(total: 10_000)
        let capped = try await WatchlistClient.all(liveContext(huge), token: "t")
        #expect(capped.count == 500)
        #expect(await huge.requests.count == 10)

        let exact = Self.pagedDiscover(total: 50)
        #expect(try await WatchlistClient.all(liveContext(exact), token: "t").count == 50)
        #expect(await exact.requests.count == 1)

        let unsized = FakeHTTP(["discover.provider.plex.tv/library/sections/watchlist/all": FakeHTTP.json(Self.watchlistJSON.replacingOccurrences(of: #""totalSize":1,"#, with: ""))])
        #expect(try await WatchlistClient.all(liveContext(unsized), token: "t").map(\.title) == ["Afterglow"])
        #expect(await unsized.requests.count == 1)
    }

    @Test func malformedOrFailedWatchlistSurfacesTypedErrors() async throws {
        let empty = FakeHTTP(["discover.provider.plex.tv/library/sections/watchlist/all": FakeHTTP.json(#"{"MediaContainer":{"size":0}}"#)])
        #expect(try await WatchlistClient.list(liveContext(empty), token: "t").isEmpty)

        let malformed = FakeHTTP(["discover.provider.plex.tv/library/sections/watchlist/all": FakeHTTP.json(#"{"MediaContainer":{"Metadata":{"title":"No key"}}}"#)])
        await expectDecoding { () async throws(PlexError) in
            _ = try await WatchlistClient.list(liveContext(malformed), token: "t")
        }

        let rejected = FakeHTTP(["discover.provider.plex.tv/actions/addToWatchlist": FakeHTTP.json("", status: 401)])
        await expectHTTPStatus(401) { () async throws(PlexError) in
            try await WatchlistClient.add(liveContext(rejected), token: "t", ratingKey: "1")
        }
    }

    @Test func discoverKeysComeFromPlexAgentGUIDs() throws {
        func item(_ type: String, guid: String?) throws -> MediaItem {
            var object: [String: Any] = ["ratingKey": "1", "key": "/library/metadata/1", "type": type, "title": "X"]
            if let guid { object["guid"] = guid }
            return try JSONDecoder().decode(MediaItem.self, from: JSONSerialization.data(withJSONObject: object))
        }
        #expect(WatchlistClient.discoverRatingKey(for: try item("movie", guid: "plex://movie/5d776b59ad5437001f79c6f8")) == "5d776b59ad5437001f79c6f8")
        #expect(WatchlistClient.discoverRatingKey(for: try item("show", guid: "plex://show/abc")) == "abc")
        #expect(WatchlistClient.discoverRatingKey(for: try item("episode", guid: "plex://episode/abc")) == nil)
        #expect(WatchlistClient.discoverRatingKey(for: try item("movie", guid: "com.plexapp.agents.imdb://tt0111161")) == nil)
        #expect(WatchlistClient.discoverRatingKey(for: try item("movie", guid: "plex://movie/")) == nil)
        for guid in [
            "plex://movie/abc/def", "plex://movie//abc", "plex://movie/abc/", "plex://movie/abc-def",
            "plex://movie/abc?x=1", "plex://movie/abc#x", "plex://movie/ab%20c", "plex://movie/äbc",
            "plex://movie", "plex://show/a/b", "PLEX://movie/abc", "plex://user@movie/abc",
        ] {
            #expect(WatchlistClient.discoverRatingKey(for: try item("movie", guid: guid)) == nil, "\(guid)")
        }
        #expect(WatchlistClient.discoverRatingKey(for: try item("movie", guid: nil)) == nil)
    }
}

@Suite("Watch Together friends merge")
struct FriendsMergeTests {
    static let usersXML = #"""
    <MediaContainer size="3">
      <User id="81" title="Sam &amp; Jo" username="samjo" thumb="/fixtures/still.png" />
      <User id="82" title="Alex" username="alex" />
      <User id="84" title="Guest" username="" guest="1" />
    </MediaContainer>
    """#

    static let communityJSON = #"""
    {"data":{"allFriendsV2":[
      {"user":{"id":"friend-81","idRaw":81,"username":"samjo","displayName":"Sam & Jo (Community)","avatar":"https://plex.tv/a81"},"createdAt":"2024-01-01T00:00:00Z"},
      {"user":{"id":"friend-83","idRaw":"83","username":"jordan","displayName":"Jordan","avatar":"https://plex.tv/a83"},"createdAt":"2024-01-02T00:00:00Z"},
      {"user":{"id":"friend-84","idRaw":84,"username":"guest","displayName":"Guest"},"createdAt":"2024-01-03T00:00:00Z"},
      {"user":{"id":"friend-x","username":"nokey","displayName":"No Numeric ID"},"createdAt":"2024-01-04T00:00:00Z"}
    ]}}
    """#

    @Test func mergesBothDirectoriesDedupesAndDropsHomeGuests() async throws {
        let http = FakeHTTP([
            "plex.tv/api/users": { _ in HTTPResponse(status: 200, body: Data(Self.usersXML.utf8)) },
            "community.plex.tv/api": FakeHTTP.json(Self.communityJSON),
        ])
        let friends = try await FriendsClient.list(liveContext(http), token: "user-token")
        #expect(friends.map(\.id) == [82, 83, 81])
        #expect(friends.map(\.displayName) == ["Alex", "Jordan", "Sam & Jo"])
        // The shared-server entry wins; Community fills nothing it already had.
        #expect(friends.last?.thumb == "/fixtures/still.png")
        #expect(friends.first { $0.id == 83 }?.thumb == "https://plex.tv/a83")

        let graphQL = try #require(await http.requests.first { $0.method == .post })
        #expect(graphQL.url.absoluteString == "https://community.plex.tv/api")
        #expect(graphQL.headers["X-Plex-Token"] == "user-token")
        #expect(graphQL.headers["Content-Type"] == "application/json")
        let body = try #require(graphQL.body)
        let object = try #require(try JSONSerialization.jsonObject(with: body) as? [String: String])
        #expect(object["query"] == "query GetAllFriends { allFriendsV2 { user { avatar displayName id username idRaw } createdAt } }")
        #expect(object["operationName"] == "GetAllFriends")
    }

    @Test func fallsBackToWhicheverDirectoryAnswers() async throws {
        let xmlOnly = FakeHTTP([
            "plex.tv/api/users": { _ in HTTPResponse(status: 200, body: Data(Self.usersXML.utf8)) },
            "community.plex.tv/api": FakeHTTP.json(#"{"errors":[{"message":"Unauthorized"}],"data":null}"#),
        ])
        #expect(try await FriendsClient.list(liveContext(xmlOnly), token: "t").map(\.id) == [82, 81])

        let communityOnly = FakeHTTP([
            "plex.tv/api/users": FakeHTTP.json("", status: 503),
            "community.plex.tv/api": FakeHTTP.json(Self.communityJSON),
        ])
        // Without the XML directory there is no Home Guest list; Community entries are kept as sent.
        #expect(try await FriendsClient.list(liveContext(communityOnly), token: "t").map(\.id) == [84, 83, 81])

        let neither = FakeHTTP([
            "plex.tv/api/users": FakeHTTP.json("", status: 503),
            "community.plex.tv/api": FakeHTTP.json("not json"),
        ])
        await expectHTTPStatus(503) { () async throws(PlexError) in
            _ = try await FriendsClient.list(liveContext(neither), token: "t")
        }
    }

    @Test func communityErrorsAndMalformedBodiesAreDecodingFailures() async throws {
        let errors = FakeHTTP(["community.plex.tv/api": FakeHTTP.json(#"{"errors":[{"message":"Unauthorized"}]}"#)])
        do throws(PlexError) {
            _ = try await FriendsClient.communityFriends(liveContext(errors), token: "t")
            Issue.record("expected decoding")
        } catch let .decoding(_, _, reason) {
            #expect(reason == "Unauthorized")
        } catch {
            Issue.record("unexpected \(error)")
        }

        let garbage = FakeHTTP(["community.plex.tv/api": FakeHTTP.json("<html>")])
        await expectDecoding { () async throws(PlexError) in
            _ = try await FriendsClient.communityFriends(liveContext(garbage), token: "t")
        }
    }

    @Test func emulatorCommunityUsesTheEmulatorOrigin() async throws {
        let endpoints = try Endpoints.emulator(origin: try #require(URL(string: "http://127.0.0.1:32401")))
        let http = FakeHTTP([
            "127.0.0.1/api/users": { _ in HTTPResponse(status: 200, body: Data(Self.usersXML.utf8)) },
            "127.0.0.1/community/api": FakeHTTP.json(Self.communityJSON),
        ])
        let ctx = PlexContext(endpoints: endpoints, identity: Fixtures.identity, transport: http)
        #expect(try await FriendsClient.list(ctx, token: "t").map(\.id) == [82, 83, 81])
    }

    @Test func mergeFillsMissingFieldsAndHonorsExclusions() {
        let merged = FriendsClient.merge(
            [PlexFriend(id: 1, title: "", username: nil, thumb: nil), PlexFriend(id: 2, title: "Bea")],
            [PlexFriend(id: 1, title: "Ari", username: "ari", thumb: "t1"), PlexFriend(id: 3, title: "Cy")],
            excludingIDs: [3]
        )
        #expect(merged == [PlexFriend(id: 1, title: "Ari", username: "ari", thumb: "t1"), PlexFriend(id: 2, title: "Bea")])
        #expect(FriendsClient.parseUsersXML(Self.usersXML).map(\.id) == [82, 81])
    }
}
