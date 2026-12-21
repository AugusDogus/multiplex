import Foundation
import Testing
@testable import MultiplexCore

@Suite("Plex synced sidebar pinned libraries")
struct SidebarPinsTests {
    /// `experience` as Plex stores it: pins in a deliberate order (Anime before Movies), two
    /// `show` libraries, and unknown keys at every level that a write must keep.
    static let experience = #"""
    {"homeSettings":{"hubs":["continueWatching"]},"recentSearches":["dune"],
     "sidebarSettings":{"hasCompletedSetup":false,"collapsed":true,"pinnedSources":[
      {"key":"/library/sections/7/all","sourceType":"show","machineIdentifier":"machine-1",
       "providerIdentifier":"com.plexapp.plugins.library","directoryID":"7","title":"Anime",
       "serverFriendlyName":"Home","isFullOwnedServer":true,"color":"teal"},
      {"key":"/library/sections/1/all","sourceType":"movie","machineIdentifier":"machine-1",
       "providerIdentifier":"com.plexapp.plugins.library","directoryID":1,"title":"Movies"},
      {"sourceType":"show","machineIdentifier":"machine-1",
       "providerIdentifier":"com.plexapp.plugins.library","directoryID":"2","title":"TV Shows"},
      {"providerIdentifier":"tv.plex.provider.discover","title":"Discover"},
      {"machineIdentifier":"machine-2","providerIdentifier":"com.plexapp.plugins.library",
       "directoryID":"7","title":"Other Anime"}
     ]}}
    """#

    static func userBody(experience: String = SidebarPinsTests.experience) throws -> String {
        let settings: [[String: Any]] = [
            ["id": "language", "type": "string", "value": "en", "hidden": false],
            ["id": "experience", "type": "json", "value": experience, "hidden": true],
        ]
        let user: [String: Any] = ["id": 1, "uuid": "user-1", "settings": settings]
        return String(decoding: try JSONSerialization.data(withJSONObject: user), as: UTF8.self)
    }

    static func section(_ key: String, _ type: String, _ title: String) -> LibrarySection {
        LibrarySection(key: key, type: type, title: title)
    }

    static let anime = section("7", "show", "Anime")
    static let movies = section("1", "movie", "Movies")
    static let shows = section("2", "show", "TV Shows")
    static let kids = section("9", "show", "Kids")

    /// Decodes the `experience` value a `POST /api/v2/user/settings` body carries.
    static func postedExperience(_ request: HTTPRequest) throws -> [String: Any] {
        let body = try #require(request.body)
        let envelope = try #require(try JSONSerialization.jsonObject(with: body) as? [String: Any])
        #expect(envelope.keys.sorted() == ["value"])
        let value = try #require(envelope["value"] as? String)
        let entries = try #require(try JSONSerialization.jsonObject(with: Data(value.utf8)) as? [[String: Any]])
        #expect(entries.count == 1)
        let entry = try #require(entries.first)
        #expect(entry["id"] as? String == "experience")
        #expect(entry["type"] as? String == "json")
        #expect(entry["hidden"] as? Bool == true)
        let experience = try #require(entry["value"] as? String)
        return try #require(try JSONSerialization.jsonObject(with: Data(experience.utf8)) as? [String: Any])
    }

    @Test func clientsOriginIsClientsPlexTVLiveAndTheEmulatorOriginLocally() throws {
        #expect(PlexSidebarPins.clientsOrigin(.live).absoluteString == "https://clients.plex.tv")
        let origin = try #require(URL(string: "http://127.0.0.1:32401"))
        #expect(PlexSidebarPins.clientsOrigin(try Endpoints.emulator(origin: origin)) == origin)
    }

    @Test func fetchReadsPinnedSourcesInExactPlexOrder() async throws {
        let body = try Self.userBody()
        let http = FakeHTTP(["clients.plex.tv/api/v2/user": FakeHTTP.json(body)])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)

        let pins = try await PlexSidebarPins.fetch(ctx, token: "account-token")

        // The Discover entry has no identity tuple, so it is not a library pin.
        #expect(pins.pinnedSources.map(\.title) == ["Anime", "Movies", "TV Shows", "Other Anime"])
        #expect(pins.pinnedSources.map(\.directoryID) == ["7", "1", "2", "7"])
        #expect(pins.pinnedSources.filter { $0.sourceType == "show" }.count == 2)
        let anime = try #require(pins.pinnedSources.first)
        #expect(anime.key == "/library/sections/7/all")
        #expect(anime.serverFriendlyName == "Home")
        #expect(anime.isFullOwnedServer == true)
        #expect(anime.fields["color"] == .string("teal"))
        #expect(pins.isPinned(.library(machineIdentifier: "machine-1", sectionKey: "1")))
        #expect(!pins.isPinned(.library(machineIdentifier: "machine-1", sectionKey: "9")))

        let request = try #require(await http.requests.first)
        #expect(request.method == .get)
        #expect(request.url.host == "clients.plex.tv")
        #expect(request.url.path == "/api/v2/user")
        let query = URLComponents(url: request.url, resolvingAgainstBaseURL: false)?.queryItems ?? []
        #expect(Set(query.map(\.name)) == ["includeSubscriptions", "includeProviders", "includeSettings", "includeSharedSettings"])
        #expect(query.allSatisfy { $0.value == "1" })
        #expect(request.headers["X-Plex-Token"] == "account-token")
        #expect(request.headers["X-Plex-Product"] == "Plex Web")
        #expect(request.headers["Accept"] == "application/json")
        #expect(request.headers["X-Plex-Client-Identifier"] == Fixtures.identity.clientIdentifier)
    }

    @Test func accountWithoutAnExperienceSettingHasNoPins() throws {
        let url = PlexSidebarPins.clientsOrigin(.live)
        let pins = try PlexSidebarPins.parse(Data(#"{"settings":[]}"#.utf8), operation: "Load", url: url)
        #expect(pins.pinnedSources.isEmpty)
    }

    @Test func missingOrNonArraySettingsAreRefusedInsteadOfTreatedAsUnset() {
        let url = PlexSidebarPins.clientsOrigin(.live)
        let bodies = [
            #"{"id":1,"uuid":"user-1"}"#,
            #"{"settings":null}"#,
            #"{"settings":{}}"#,
            #"{"settings":"experience"}"#,
        ]
        for body in bodies {
            #expect(throws: PlexError.self, "\(body)") {
                _ = try PlexSidebarPins.parse(Data(body.utf8), operation: "Load", url: url)
            }
        }
    }

    @Test func experienceEntryThatIsNotAJSONSettingIsRefusedWhateverItsType() {
        let url = PlexSidebarPins.clientsOrigin(.live)
        let pins = #"{\"sidebarSettings\":{\"pinnedSources\":[]}}"#
        let bodies = [
            #"{"settings":[{"id":"experience","type":"string","value":"\#(pins)"}]}"#,
            #"{"settings":[{"id":"experience","value":"\#(pins)"}]}"#,
            #"{"settings":[{"id":"language","type":"string","value":"en"},{"id":"experience","type":"text","value":"\#(pins)"}]}"#,
            #"{"settings":[{"id":"experience","type":"json"}]}"#,
            #"{"settings":[{"id":"experience","type":"json","value":{"sidebarSettings":{}}}]}"#,
            #"{"settings":[{"id":"experience","type":"json","value":null}]}"#,
        ]
        for body in bodies {
            #expect(throws: PlexError.self, "\(body)") {
                _ = try PlexSidebarPins.parse(Data(body.utf8), operation: "Load", url: url)
            }
        }
    }

    @Test func newPinsUsePlexWebSourceTypesAndKeys() {
        let cases: [(section: String, sourceType: String)] = [
            ("movie", "movies"), ("show", "tv"), ("artist", "music"), ("photo", "photo"), ("mixed", "mixed"),
        ]
        for (type, sourceType) in cases {
            let pin = PinnedSource(section: Self.section("3", type, "Library"), server: Fixtures.server)
            #expect(pin.sourceType == sourceType)
            #expect(pin.key == "source--\(sourceType)--machine-1--com.plexapp.plugins.library--3")
            #expect(pin.identity == .library(machineIdentifier: "machine-1", sectionKey: "3"))
        }
    }

    @Test func unreadableSettingsAreRefusedInsteadOfTreatedAsEmpty() {
        let url = PlexSidebarPins.clientsOrigin(.live)
        let bodies = [
            #"{"id":1}"#,
            #"{"settings":[{"id":"experience","type":"json","value":"not json"}]}"#,
            #"{"settings":[{"id":"experience","type":"json","value":"[1]"}]}"#,
            #"{"settings":[{"id":"experience","type":"json","value":"{\"sidebarSettings\":[]}"}]}"#,
            #"{"settings":[{"id":"experience","type":"json","value":"{\"sidebarSettings\":{\"pinnedSources\":{}}}"}]}"#,
        ]
        for body in bodies {
            #expect(throws: PlexError.self) {
                _ = try PlexSidebarPins.parse(Data(body.utf8), operation: "Load", url: url)
            }
        }
    }

    @Test func pinRoundTripAppendsAndPreservesUnknownExperienceFields() async throws {
        let body = try Self.userBody()
        let http = FakeHTTP([
            "clients.plex.tv/api/v2/user": FakeHTTP.json(body),
            "clients.plex.tv/api/v2/user/settings": FakeHTTP.json(#"{"settings":[]}"#),
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        let source = PinnedSource(section: Self.kids, server: Fixtures.server)

        let saved = try await PlexSidebarPins.setPinned(true, source, ctx, token: "account-token")
        #expect(saved.pinnedSources.map(\.title) == ["Anime", "Movies", "TV Shows", "Other Anime", "Kids"])

        let requests = await http.requests
        #expect(requests.map(\.method) == [.get, .post])
        let post = try #require(requests.last)
        #expect(post.url.path == "/api/v2/user/settings")
        #expect(post.url.query == "sharedSettings=1")
        #expect(post.headers["Content-Type"] == "application/json")
        #expect(post.headers["Accept"] == "application/json")
        #expect(post.headers["X-Plex-Token"] == "account-token")
        #expect(post.headers["X-Plex-Product"] == "Plex Web")
        let sessionID = try #require(post.headers["X-Plex-Session-Identifier"])
        #expect(UUID(uuidString: sessionID) != nil)

        let experience = try Self.postedExperience(post)
        #expect((experience["homeSettings"] as? [String: Any])?["hubs"] as? [String] == ["continueWatching"])
        #expect(experience["recentSearches"] as? [String] == ["dune"])
        let sidebar = try #require(experience["sidebarSettings"] as? [String: Any])
        #expect(sidebar["hasCompletedSetup"] as? Bool == false)
        #expect(sidebar["collapsed"] as? Bool == true)
        let pinned = try #require(sidebar["pinnedSources"] as? [[String: Any]])
        #expect(pinned.map { $0["title"] as? String } == ["Anime", "Movies", "TV Shows", "Discover", "Other Anime", "Kids"])
        #expect(pinned.first?["color"] as? String == "teal")
        #expect(pinned[1]["directoryID"] as? Int == 1)
        let kids = try #require(pinned.last)
        #expect(kids["key"] as? String == "source--tv--machine-1--com.plexapp.plugins.library--9")
        #expect(kids["sourceType"] as? String == "tv")
        #expect(kids["machineIdentifier"] as? String == "machine-1")
        #expect(kids["providerIdentifier"] as? String == "com.plexapp.plugins.library")
        #expect(kids["directoryID"] as? String == "9")
        #expect(kids["serverFriendlyName"] as? String == "Home")
        #expect(kids["isFullOwnedServer"] as? Bool == false)
    }

    @Test func unpinRoundTripRemovesOnlyTheMatchingIdentityTuple() async throws {
        let body = try Self.userBody()
        let http = FakeHTTP([
            "clients.plex.tv/api/v2/user": FakeHTTP.json(body),
            "clients.plex.tv/api/v2/user/settings": FakeHTTP.json(#"{"settings":[]}"#),
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        let source = PinnedSource(section: Self.anime, server: Fixtures.server)

        let saved = try await PlexSidebarPins.setPinned(false, source, ctx, token: "account-token")
        // Same directoryID on another server stays pinned.
        #expect(saved.pinnedSources.map(\.title) == ["Movies", "TV Shows", "Other Anime"])

        let post = try #require(await http.requests.last)
        let experience = try Self.postedExperience(post)
        #expect(experience["recentSearches"] as? [String] == ["dune"])
        let sidebar = try #require(experience["sidebarSettings"] as? [String: Any])
        let pinned = try #require(sidebar["pinnedSources"] as? [[String: Any]])
        #expect(pinned.map { $0["title"] as? String } == ["Movies", "TV Shows", "Discover", "Other Anime"])
    }

    @Test func firstPinCreatesSidebarSettingsAndCompletesSetup() async throws {
        let http = FakeHTTP([
            "clients.plex.tv/api/v2/user": FakeHTTP.json(#"{"settings":[{"id":"experience","type":"json","value":"{\"homeSettings\":{}}"}]}"#),
            "clients.plex.tv/api/v2/user/settings": FakeHTTP.json("{}"),
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        _ = try await PlexSidebarPins.setPinned(true, PinnedSource(section: Self.movies, server: Fixtures.server), ctx, token: "t")
        let experience = try Self.postedExperience(try #require(await http.requests.last))
        #expect(experience["homeSettings"] is [String: Any])
        let sidebar = try #require(experience["sidebarSettings"] as? [String: Any])
        #expect(sidebar["hasCompletedSetup"] as? Bool == true)
        #expect((sidebar["pinnedSources"] as? [[String: Any]])?.map { $0["title"] as? String } == ["Movies"])
    }

    @Test func failedSaveIsATypedErrorAndNothingIsReturned() async throws {
        let body = try Self.userBody()
        let http = FakeHTTP([
            "clients.plex.tv/api/v2/user": FakeHTTP.json(body),
            "clients.plex.tv/api/v2/user/settings": FakeHTTP.json(#"{"error":"nope"}"#, status: 500),
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        await #expect(throws: PlexError.httpStatus(operation: "Pin library", url: "https://clients.plex.tv/api/v2/user/settings?sharedSettings=1", status: 500)) {
            _ = try await PlexSidebarPins.setPinned(true, PinnedSource(section: Self.kids, server: Fixtures.server), ctx, token: "t")
        }
    }

    @Test func librariesOrderPinnedFirstInPinOrderThenServerOrder() throws {
        let url = PlexSidebarPins.clientsOrigin(.live)
        let pins = try PlexSidebarPins.parse(Data(try Self.userBody().utf8), operation: "Load", url: url)
        let libraries = [Self.movies, Self.shows, Self.kids, Self.anime, Self.section("4", "artist", "Music")]
            .map { Library(kind: MediaKind(sectionType: $0.type) ?? .movies, section: $0, items: []) }

        let ordered = pins.ordered(libraries, machineIdentifier: "machine-1")
        #expect(ordered.map(\.section.title) == ["Anime", "Movies", "TV Shows", "Kids", "Music"])

        // Pins belong to a server: machine-2 has only its own Anime (directory 7) pinned.
        let elsewhere = pins.ordered(libraries, machineIdentifier: "machine-2")
        #expect(elsewhere.map(\.section.title) == ["Anime", "Movies", "TV Shows", "Kids", "Music"])
        let other = pins.ordered(libraries, machineIdentifier: "machine-3")
        #expect(other.map(\.section.title) == ["Movies", "TV Shows", "Kids", "Anime", "Music"])
    }

    @Test func pinAndUnpinHelpersKeepOrderAndAreIdempotent() throws {
        let url = PlexSidebarPins.clientsOrigin(.live)
        let pins = try PlexSidebarPins.parse(Data(try Self.userBody().utf8), operation: "Load", url: url)
        let kids = PinnedSource(section: Self.kids, server: Fixtures.server)

        let pinned = pins.pinning(kids)
        #expect(pinned.pinnedSources.map(\.title).last == "Kids")
        #expect(pinned.pinning(kids).pinnedSources == pinned.pinnedSources)
        #expect(pinned.isPinned(kids.identity))

        let unpinned = pinned.unpinning(kids.identity)
        #expect(unpinned.pinnedSources == pins.pinnedSources)
        #expect(!unpinned.isPinned(kids.identity))
        #expect(unpinned.experience["recentSearches"] == pins.experience["recentSearches"])
        #expect(unpinned.unpinning(kids.identity).pinnedSources == unpinned.pinnedSources)
    }
}
