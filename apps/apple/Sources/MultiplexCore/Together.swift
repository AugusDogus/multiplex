import Foundation

public struct RoomUser: Codable, Sendable, Equatable, Identifiable {
    public let id: Int
    public let title: String

    public init(id: Int, title: String) {
        self.id = id
        self.title = title
    }

    /// Whoever has no name that can be shown is in the room all the same, which others then have not left.
    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        id = try c.decode(Int.self, forKey: .id)
        title = try c.decodeIfPresent(String.self, forKey: .title) ?? "Someone"
    }
}

/// A `together.plex.tv` Watch Together room.
public struct Room: Codable, Sendable, Equatable, Identifiable {
    public let id: String
    public let title: String
    public let type: String?
    public let sourceUri: String?
    public let syncplayHost: String?
    public let syncplayPort: Int?
    public let users: [RoomUser]
    /// The account that made the room.
    public var createdBy: Int?
    /// When it was made, in whole seconds.
    public var startsAt: Int?

    /// Who made the room. Where nothing says so, they are listed first.
    public var hostID: Int? { createdBy ?? users.first?.id }

    /// A room that everybody but the account `userID` has left. Plex keeps listing it to them until they
    /// leave too, or it expires. In one that somebody else made there is nothing to join any more.
    public func isAbandoned(for userID: Int) -> Bool {
        guard let createdBy, createdBy != userID else { return false }
        return users.allSatisfy { $0.id == userID }
    }

    public var source: SourceURI? { sourceUri.flatMap(SourceURI.init(parsing:)) }
}

/// `server://<machineIdentifier>/com.plexapp.plugins.library<key>`, as Plex clients name what
/// a room plays. Parsing accepts the provider segment as optional and only server-relative keys.
public struct SourceURI: Sendable, Equatable {
    static let libraryProvider = "/com.plexapp.plugins.library"

    public let machineIdentifier: String
    public let key: String

    public init(machineIdentifier: String, key: String) {
        self.machineIdentifier = machineIdentifier
        self.key = key
    }

    public init?(parsing uri: String) {
        let prefix = "server://"
        guard uri.hasPrefix(prefix) else { return nil }
        let rest = uri.dropFirst(prefix.count)
        guard let slash = rest.firstIndex(of: "/"), slash > rest.startIndex, rest.index(after: slash) < rest.endIndex else {
            return nil
        }
        var key = String(rest[slash...])
        if key.hasPrefix(Self.libraryProvider + "/") { key.removeFirst(Self.libraryProvider.count) }
        guard key.hasPrefix("/"), !key.hasPrefix("//"), !key.contains("\\") else { return nil }
        machineIdentifier = String(rest[..<slash])
        self.key = key
    }

    public var rawValue: String { "server://\(machineIdentifier)\(Self.libraryProvider)\(key)" }
}

/// Direct `together.plex.tv` room CRUD. No Multiplex service sits in between.
public enum Together {
    private struct CreateBody: Encodable {
        let title: String
        let sourceUri: String
        let users: [Int]
    }

    private struct RoomList: Decodable { let rooms: Listing<Room> }

    private struct InviteBody: Encodable { let users: [Int] }

    private static func url(_ ctx: PlexContext, _ path: String, _ op: String) throws(PlexError) -> URL {
        try PlexURL.make(ctx.endpoints.together, path: path, operation: op)
    }

    private static func roomPath(_ id: String) -> String { "/rooms/\(PlexURL.encodePathSegment(id))" }

    public static func create(
        _ ctx: PlexContext,
        session: PlexSession,
        title: String,
        source: SourceURI,
        invite users: [Int] = []
    ) async throws(PlexError) -> Room {
        let op = "Create Watch Together room"
        let body: Data
        do {
            body = try JSONEncoder().encode(CreateBody(title: title, sourceUri: source.rawValue, users: users))
        } catch {
            throw .decoding(operation: op, url: ctx.endpoints.together.absoluteString, reason: "could not encode request: \(error)")
        }
        return try await ctx.json(op, .post, url: url(ctx, "/rooms", op), as: Room.self, token: session.token, body: body)
    }

    public static func list(_ ctx: PlexContext, session: PlexSession) async throws(PlexError) -> [Room] {
        let op = "List Watch Together rooms"
        return try await ctx.json(op, url: url(ctx, "/rooms", op), as: RoomList.self, token: session.token).rooms.elements
            .filter { !$0.isAbandoned(for: session.user.id) }
    }

    public static func get(_ ctx: PlexContext, session: PlexSession, id: String) async throws(PlexError) -> Room {
        let op = "Load Watch Together room"
        return try await ctx.json(op, url: url(ctx, roomPath(id), op), as: Room.self, token: session.token)
    }

    /// Live `together.plex.tv` has no join endpoint: joining is opening SyncPlay for the room.
    /// Only the emulator tracks membership over `POST /rooms/:id/join`.
    public static func join(_ ctx: PlexContext, session: PlexSession, id: String) async throws(PlexError) -> Room {
        guard ctx.endpoints.isEmulator else { return try await get(ctx, session: session, id: id) }
        let op = "Join Watch Together room"
        return try await ctx.json(op, .post, url: url(ctx, roomPath(id) + "/join", op), as: Room.self, token: session.token)
    }

    /// Takes this account out of a room for good, whoever made it: `DELETE /rooms/{id}`. The others keep the
    /// room, which ends with the last of them. Whoever is out already is told 403 or 404, and has what they wanted.
    public static func leave(_ ctx: PlexContext, session: PlexSession, id: String) async throws(PlexError) {
        let op = "Leave Watch Together room"
        do throws(PlexError) {
            _ = try await ctx.send(op, .delete, url: url(ctx, roomPath(id), op), token: session.token)
        } catch {
            if case .httpStatus(_, _, 403...404) = error { return }
            throw error
        }
    }

    /// SyncPlay endpoint for `room`, honoring its advertised `syncplayHost` / `syncplayPort` only
    /// when they stay on `*.plex.tv` (live) or on the configured emulator origin.
    public static func syncPlayURL(_ ctx: PlexContext, room: Room) throws(PlexError) -> URL {
        let base = ctx.endpoints.syncPlay
        guard var components = URLComponents(url: base, resolvingAgainstBaseURL: true) else {
            throw .invalidURL(operation: "Open SyncPlay socket", value: base.absoluteString)
        }
        let host = room.syncplayHost ?? components.host ?? ""
        let port = room.syncplayHost == nil ? room.syncplayPort ?? components.port : room.syncplayPort
        func refuse(_ reason: String) -> PlexError {
            .syncPlay(.unsafeEndpoint(room: room.id, endpoint: "\(host):\(port.map(String.init) ?? "default")", reason: reason))
        }
        let allowed = CharacterSet(charactersIn: "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-")
        guard !host.isEmpty, host.unicodeScalars.allSatisfy(allowed.contains), (port ?? 0) >= 0, (port ?? 0) <= 65_535 else {
            throw refuse("is not a valid host and port")
        }
        components.host = host
        components.port = port
        guard let url = components.url else { throw refuse("is not a valid address") }
        let resolved = host.lowercased()
        switch ctx.endpoints.kind {
        case .live:
            guard resolved == "syncplay.plex.tv" || resolved.hasSuffix(".plex.tv") || resolved.hasSuffix(".syncplay.plex.services") else { throw refuse("is not a Plex SyncPlay host") }
        case let .emulator(origin):
            let expected = URLComponents(url: origin, resolvingAgainstBaseURL: true)
            guard resolved == expected?.host?.lowercased(), port == expected?.port else {
                throw refuse("is not the configured emulator (\(origin.absoluteString))")
            }
        }
        return url
    }

    /// `POST /rooms/{id}/invite` with `{ "users": [Int] }`: invites Plex friends to an existing room.
    /// An empty list sends nothing.
    public static func invite(_ ctx: PlexContext, session: PlexSession, roomId: String, users: [Int]) async throws(PlexError) {
        guard !users.isEmpty else { return }
        let op = "Invite friends to Watch Together room"
        let body: Data
        do {
            body = try JSONEncoder().encode(InviteBody(users: users))
        } catch {
            throw .decoding(operation: op, url: ctx.endpoints.together.absoluteString, reason: "could not encode request: \(error)")
        }
        _ = try await ctx.send(op, .post, url: url(ctx, roomPath(roomId) + "/invite", op), token: session.token, body: body)
    }
}
