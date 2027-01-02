import Foundation
import Synchronization

/// Keeps what the pages read from the servers, so that a start, or a page opened while its server is away,
/// has something to show at once. It keeps the answers as they came, for each profile and server apart, and
/// they are read by the same code. An answer that this version cannot read is as good as none.
public final class PageKeeper: Sendable {
    private struct Scope: Equatable {
        let profile: String
        let servers: [VerifiedServer]
        /// What must never be written.
        let secrets: [String]
    }

    /// Goes up when what is kept can no longer be read as it was.
    private static let version = 1
    /// What pages are made of. Nothing else is kept: an account's own answers hold its tokens.
    private static let kept = [
        "/hubs", "/library/sections", "/library/metadata/", "/library/collections/", "/playlists",
        "/livetv/dvrs", "/livetv/epg/channels",
    ]
    private static let notKept = ["/hubs/search"]
    private static let watchlist = "/library/sections/watchlist/all"

    private let folder: URL
    private let files: FileCache
    private let scope = Mutex<Scope?>(nil)

    /// - Parameter folder: Where the system may take things away when it needs the space.
    public init(folder: URL, limit: Int = 40_000_000) {
        self.folder = folder
        files = FileCache(folder.appendingPathComponent("v\(Self.version)", isDirectory: true), limit: limit)
    }

    /// Whose answers are kept and read from now on; nobody's without a profile.
    public func use(profile: String?, servers: [VerifiedServer], token: String?) {
        scope.withLock {
            $0 = profile.map { Scope(profile: $0, servers: servers, secrets: (servers.map(\.accessToken) + [token ?? ""]).filter { !$0.isEmpty }) }
        }
    }

    /// Forgets everything, of every profile.
    public func wipe() async {
        scope.withLock { $0 = nil }
        await files.removeAll()
        try? FileManager.default.removeItem(at: folder)
    }

    private func name(of request: HTTPRequest, in scope: Scope) -> String? {
        guard request.method == .get else { return nil }
        let path = request.url.path
        if let server = scope.servers.first(where: { PlexURL.sameOrigin($0.uri, request.url) }), path != Self.watchlist {
            guard Self.kept.contains(where: path.hasPrefix), !Self.notKept.contains(where: path.hasPrefix) else { return nil }
            return StableName.of(request.url, on: server.machineIdentifier, for: scope.profile)
        }
        return path == Self.watchlist ? StableName.of(request.url, on: "plex", for: scope.profile) : nil
    }

    func keep(_ response: HTTPResponse, for request: HTTPRequest) {
        guard (200..<300).contains(response.status), let scope = scope.withLock({ $0 }), let name = name(of: request, in: scope) else { return }
        Task.detached(priority: .utility) { [self] in
            await files.write(Self.withoutTokens(response.body, scope.secrets), as: name) {
                // Signed out, or somebody else's turn.
                self.scope.withLock { $0?.profile == scope.profile }
            }
        }
    }

    func answer(to request: HTTPRequest) async -> HTTPResponse? {
        guard let scope = scope.withLock({ $0 }), let name = name(of: request, in: scope), let body = await files.read(name) else { return nil }
        return HTTPResponse(status: 200, body: body)
    }

    /// Servers put tokens into some of the addresses they send.
    static func withoutTokens(_ body: Data, _ secrets: [String]) -> Data {
        let marks = ["X-Plex-Token"] + secrets
        guard marks.contains(where: { body.range(of: Data($0.utf8)) != nil }) else { return body }
        var text = String(decoding: body, as: UTF8.self)
        for secret in secrets { text = text.replacingOccurrences(of: secret, with: "") }
        text = text.replacingOccurrences(of: #"X-Plex-Token(=|%3D)[A-Za-z0-9_.~-]*"#, with: "X-Plex-Token$1", options: .regularExpression)
        return Data(text.utf8)
    }
}

/// Answers from what was kept, and otherwise as if nobody had asked.
struct KeptTransport: HTTPTransport {
    let keeper: PageKeeper

    func send(_ request: HTTPRequest, operation: String) async throws(PlexError) -> HTTPResponse {
        guard let answer = await keeper.answer(to: request) else { throw .cancelled(operation: operation) }
        return answer
    }
}

extension PlexContext {
    /// The same context, for what was read last time.
    public func lastTime(_ keeper: PageKeeper) -> PlexContext {
        PlexContext(endpoints: endpoints, identity: identity, transport: KeptTransport(keeper: keeper))
    }
}

/// Who was signed in and where, for a start that does not wait for plex.tv. It holds the servers' tokens, so
/// it belongs in the Keychain.
public struct KeptAccount: Codable, Sendable, Equatable {
    public let user: PlexUser
    public let servers: [VerifiedServer]
    /// Machine identifier of the server that was open.
    public let current: String
    private let sidebar: JSONValue?
    /// The profiles of the Plex Home; `nil` when nobody had asked yet.
    public let profiles: [HomeUser]?

    public init(user: PlexUser, servers: [VerifiedServer], current: String, pins: SidebarPins?, profiles: [HomeUser]? = nil) {
        self.profiles = profiles
        self.user = user
        self.servers = servers
        self.current = current
        sidebar = pins?.experience["sidebarSettings"]
    }

    public var server: VerifiedServer? { servers.first { $0.machineIdentifier == current } }
    public var pins: SidebarPins? { sidebar.map { SidebarPins(experience: ["sidebarSettings": $0]) } }
}
