import Foundation
import Testing
@testable import MultiplexCore

/// Opening a server lists its libraries, never their items; Watchlist titles are looked up by guid.
@Suite("Watchlist titles by guid") struct WatchlistTitlesTests {
    private static let sections = FakeHTTP.json(#"""
    {"MediaContainer":{"Directory":[{"key":"1","type":"movie","title":"Movies"},{"key":"2","type":"show","title":"TV Shows"},
     {"key":"4","type":"artist","title":"Music"},{"key":"9","type":"unknown","title":"Other"}]}}
    """#)

    /// `count` items named `plex://<type>/<n>`, narrowed by the `guid` filter unless it is ignored.
    private static func items(_ type: String, count: Int, filters: Bool = true) -> FakeHTTP.Route {
        { request in
            let wanted = guids(in: request)
            let rows = (0..<count).map { "plex://\(type)/\($0)" }.filter { !filters || wanted.contains($0) }.map { guid in
                #"{"ratingKey":"\#(guid.dropFirst(7))","key":"/library/metadata/1","guid":"\#(guid)","type":"\#(type)","title":"T"}"#
            }
            return HTTPResponse(status: 200, body: Data(#"{"MediaContainer":{"Metadata":[\#(rows.joined(separator: ","))]}}"#.utf8))
        }
    }

    private static func guids(in request: HTTPRequest) -> [String] {
        let items = URLComponents(url: request.url, resolvingAgainstBaseURL: false)?.queryItems
        return items?.first { $0.name == "guid" }?.value?.split(separator: ",").map(String.init) ?? []
    }

    private static func pms(filters: Bool = true) -> FakeHTTP {
        FakeHTTP([
            "pms.test/library/sections": sections,
            "pms.test/library/sections/1/all": items("movie", count: 200, filters: filters),
            "pms.test/library/sections/2/all": items("show", count: 10, filters: filters),
        ])
    }

    private static func server() throws -> VerifiedServer {
        VerifiedServer(name: "Den", machineIdentifier: "m", uri: try #require(URL(string: "https://pms.test")), accessToken: "secret", local: true, relay: false)
    }

    private func context(_ http: FakeHTTP) -> PlexContext {
        PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
    }

    @Test func listingTheLibrariesAsksForNoItems() async throws {
        let http = Self.pms()
        let libraries = try await LibraryClient.libraries(context(http), Self.server())
        #expect(libraries.map(\.kind) == [.movies, .tv, .music])
        #expect(await http.requests.map(\.url.path) == ["/library/sections"])
    }

    @Test func titlesAreFoundByGUIDInMovieAndShowLibrariesOnly() async throws {
        let http = Self.pms(), ctx = context(http), server = try Self.server()
        let found = try await LibraryClient.withTitles(ctx, server, LibraryClient.libraries(ctx, server), guids: ["plex://movie/7", "plex://show/3", "plex://movie/999"]).libraries
        #expect(found.map { $0.items.map(\.ratingKey) } == [["movie/7"], ["show/3"], []])
        let lookups = await http.requests.dropFirst()
        #expect(Set(lookups.map(\.url.path)) == ["/library/sections/1/all", "/library/sections/2/all"])
        #expect(lookups.allSatisfy { Self.guids(in: $0).count == 3 && $0.headers["X-Plex-Token"] == "secret" })
    }

    @Test func aLongWatchlistIsLookedUpInBatchesThatKeepURLsShort() async throws {
        let http = Self.pms(), ctx = context(http), server = try Self.server()
        let movies = try await LibraryClient.libraries(ctx, server).filter { $0.kind == .movies }
        let found = await LibraryClient.withTitles(ctx, server, movies, guids: Set((0..<120).map { "plex://movie/\($0)" })).libraries
        #expect(found.first?.items.count == 120)
        let lookups = await http.requests.dropFirst()
        #expect(lookups.map { Self.guids(in: $0).count } == [50, 50, 20])
        #expect(lookups.allSatisfy { $0.url.absoluteString.count < 4_000 })
    }

    @Test func aServerThatIgnoresTheFilterStillMatchesTheRightTitles() async throws {
        let ctx = context(Self.pms(filters: false)), server = try Self.server()
        let found = try await LibraryClient.withTitles(ctx, server, LibraryClient.libraries(ctx, server), guids: ["plex://movie/7", "plex://show/3"]).libraries
        #expect(found.flatMap(\.items).map(\.ratingKey) == ["movie/7", "show/3"])
    }

    @Test func refreshingTheLibrariesKeepsTitlesAlreadyFound() async throws {
        let ctx = context(Self.pms()), server = try Self.server()
        let found = try await LibraryClient.withTitles(ctx, server, LibraryClient.libraries(ctx, server), guids: ["plex://movie/7"]).libraries
        #expect(try await LibraryClient.libraries(ctx, server, keeping: found) == found)
    }

    @Test func aFailedLookupIsReported() async throws {
        let http = FakeHTTP(["pms.test/library/sections": Self.sections, "pms.test/library/sections/1/all": Self.items("movie", count: 1)])
        let ctx = context(http), server = try Self.server()
        let libraries = try await LibraryClient.libraries(ctx, server)
        #expect(await LibraryClient.withTitles(ctx, server, libraries, guids: ["plex://movie/0"]).failures.count == 1)
    }
}
