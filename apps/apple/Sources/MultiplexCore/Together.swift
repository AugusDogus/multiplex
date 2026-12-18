import Foundation

public struct RoomUser: Codable, Sendable, Equatable, Identifiable {
    public let id: Int
    public let title: String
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

    public var source: SourceURI? { sourceUri.flatMap(SourceURI.init(parsing:)) }
}

/// `server://<machineIdentifier>/<key>`: how a room names what it plays.
public struct SourceURI: Sendable, Equatable {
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
        machineIdentifier = String(rest[..<slash])
        key = String(rest[slash...])
    }

    public var rawValue: String { "server://\(machineIdentifier)\(key)" }
}

/// Direct `together.plex.tv` room CRUD. No Multiplex service sits in between.
public enum Together {
    private struct CreateBody: Encodable {
        let title: String
        let sourceUri: String
        let users: [Int]
    }

    private struct RoomList: Decodable { let rooms: [Room] }

    private static func url(_ ctx: PlexContext, _ path: String, _ op: String) throws(PlexError) -> URL {
        try PlexURL.make(ctx.endpoints.together, path: path, operation: op)
    }

    private static func roomPath(_ id: String) -> String { "/rooms/\(PlexURL.encode(id))" }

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
        return try await ctx.json(op, url: url(ctx, "/rooms", op), as: RoomList.self, token: session.token).rooms
    }

    public static func get(_ ctx: PlexContext, session: PlexSession, id: String) async throws(PlexError) -> Room {
        let op = "Load Watch Together room"
        return try await ctx.json(op, url: url(ctx, roomPath(id), op), as: Room.self, token: session.token)
    }

    public static func join(_ ctx: PlexContext, session: PlexSession, id: String) async throws(PlexError) -> Room {
        let op = "Join Watch Together room"
        return try await ctx.json(op, .post, url: url(ctx, roomPath(id) + "/join", op), as: Room.self, token: session.token)
    }

    public static func leave(_ ctx: PlexContext, session: PlexSession, id: String) async throws(PlexError) {
        let op = "Leave Watch Together room"
        _ = try await ctx.send(op, .post, url: url(ctx, roomPath(id) + "/leave", op), token: session.token)
    }

    public static func remove(_ ctx: PlexContext, session: PlexSession, id: String) async throws(PlexError) {
        let op = "Delete Watch Together room"
        _ = try await ctx.send(op, .delete, url: url(ctx, roomPath(id), op), token: session.token)
    }
}
