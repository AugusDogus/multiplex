import Foundation
import Testing
@testable import MultiplexCore

@Suite("What the pages showed last time")
struct PageKeeperTests {
    private let hubs = #"{"MediaContainer":{"Hub":[]}}"#

    private func context(_ http: FakeHTTP, _ keeper: PageKeeper) -> PlexContext {
        PlexContext(endpoints: .live, identity: Fixtures.identity, transport: ServerPulse(http, keeper: keeper))
    }

    private func server(_ name: String) -> FakeHTTP {
        let host = Fixtures.server.uri.host ?? ""
        let list = { (title: String) in #"{"MediaContainer":{"Directory":[{"key":"1","type":"movie","title":"\#(title)"}]}}"# }
        return FakeHTTP([
            "\(host)/library/sections": FakeHTTP.json(list(name)),
            "\(host)/library/metadata/7": FakeHTTP.json(
                #"{"MediaContainer":{"Metadata":[{"ratingKey":"7","key":"/library/metadata/7","type":"movie","title":"Heat","#
                    + #""thumb":"/x?X-Plex-Token=\#(Fixtures.server.accessToken)&w=1","art":"https://h/a?X-Plex-Token=other-secret"}]}}"#
            ),
            "\(host)/identity": FakeHTTP.json(#"{"MediaContainer":{"machineIdentifier":"m","token":"\#(Fixtures.server.accessToken)"}}"#),
            "plex.tv/api/v2/user": FakeHTTP.json(#"{"id":1,"uuid":"u","username":"a","title":"A","authToken":"account-secret"}"#),
        ])
    }

    /// Files are written behind the answer.
    private func settled(_ folder: Folder, _ count: Int) async throws {
        for _ in 0..<200 where folder.files.count < count { try await Task.sleep(for: .milliseconds(5)) }
        try await Task.sleep(for: .milliseconds(20))
    }

    @Test func aPageIsReadAgainWithoutItsServer() async throws {
        let folder = Folder(), keeper = PageKeeper(folder: folder.url)
        keeper.use(profile: "u", servers: [Fixtures.server], token: "account-secret")
        let live = context(server("Movies"), keeper)
        _ = try await PlexLibrary.sections(live, Fixtures.server)
        try await settled(folder, 1)
        #expect(try await PlexLibrary.sections(live.lastTime(keeper), Fixtures.server).map(\.title) == ["Movies"])
        // What was not opened is as if nobody had asked.
        await #expect(throws: PlexError.cancelled(operation: "Load /library/metadata/7")) {
            try await PlexLibrary.metadata(live.lastTime(keeper), Fixtures.server, ratingKey: "7")
        }
        // The next start, and another address of the same server.
        let moved = VerifiedServer(
            name: "Haus", machineIdentifier: Fixtures.server.machineIdentifier, uri: builtIn("https://elsewhere.plex.direct"),
            accessToken: "new", local: false, relay: true
        )
        let next = PageKeeper(folder: folder.url)
        next.use(profile: "u", servers: [moved], token: nil)
        #expect(try await PlexLibrary.sections(live.lastTime(next), moved).map(\.title) == ["Movies"])
    }

    @Test func noTokenIsEverWritten() async throws {
        let folder = Folder(), keeper = PageKeeper(folder: folder.url)
        keeper.use(profile: "u", servers: [Fixtures.server], token: "account-secret")
        let live = context(server("Movies"), keeper)
        _ = try await PlexLibrary.metadata(live, Fixtures.server, ratingKey: "7")
        _ = try await PlexAuth.signIn(live, token: "account-secret")
        _ = await Discovery.check(live, Fixtures.server)
        try await settled(folder, 1)
        #expect(folder.files.count == 1)
        for (name, text) in folder.files {
            for secret in [Fixtures.server.accessToken, "account-secret", "other-secret"] {
                #expect(!text.contains(secret) && !name.contains(secret))
            }
        }
        let item = try await PlexLibrary.metadata(live.lastTime(keeper), Fixtures.server, ratingKey: "7")
        #expect(item.title == "Heat" && item.thumb == "/x?X-Plex-Token=&w=1")
    }

    @Test func profilesNeverSeeEachOthersAndSigningOutLeavesNothing() async throws {
        let folder = Folder(), keeper = PageKeeper(folder: folder.url)
        let live = context(server("Movies"), keeper)
        // Nobody is signed in yet.
        _ = try await PlexLibrary.sections(live, Fixtures.server)
        keeper.use(profile: "u", servers: [Fixtures.server], token: nil)
        _ = try await PlexLibrary.sections(live, Fixtures.server)
        try await settled(folder, 1)
        #expect(folder.files.count == 1)
        keeper.use(profile: "kids", servers: [Fixtures.server], token: nil)
        await #expect(throws: PlexError.self) { try await PlexLibrary.sections(live.lastTime(keeper), Fixtures.server) }
        await keeper.wipe()
        #expect(!FileManager.default.fileExists(atPath: folder.url.path))
        _ = try await PlexLibrary.sections(live, Fixtures.server)
        try await settled(folder, 1)
        #expect(folder.files.isEmpty)
    }

    @Test func whatCannotBeReadIsAsGoodAsNothing() async throws {
        let folder = Folder(), keeper = PageKeeper(folder: folder.url)
        keeper.use(profile: "u", servers: [Fixtures.server], token: nil)
        let live = context(server("Movies"), keeper)
        _ = try await PlexLibrary.sections(live, Fixtures.server)
        try await settled(folder, 1)
        let file = try #require(FileManager.default.enumerator(at: folder.url, includingPropertiesForKeys: nil)?.compactMap { $0 as? URL }.first { !$0.hasDirectoryPath })
        try Data("{ half".utf8).write(to: file)
        await #expect(throws: PlexError.self) { try await PlexLibrary.sections(live.lastTime(keeper), Fixtures.server) }
    }

    @Test func theLastAccountComesBackWhole() throws {
        let user = PlexUser(id: 1, uuid: "u", username: "a", title: "A", thumb: nil)
        let source = PinnedSource(section: LibrarySection(key: "1", type: "movie", title: "Movies"), server: Fixtures.server)
        let account = KeptAccount(user: user, servers: [Fixtures.server], current: Fixtures.server.machineIdentifier, pins: SidebarPins().pinning(source))
        let back = try JSONDecoder().decode(KeptAccount.self, from: JSONEncoder().encode(account))
        #expect(back == account && back.server == Fixtures.server && back.pins?.pinnedSources == [source])
    }
}
