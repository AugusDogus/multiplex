import Foundation

/// One member profile inside a Plex Home.
public struct HomeUser: Codable, Sendable, Equatable, Hashable, Identifiable {
    public let id: Int
    public let uuid: String
    public let title: String
    public let username: String?
    public let thumb: String?
    public let isAdmin: Bool
    public let isProtected: Bool
    public let isRestricted: Bool
    public let isGuest: Bool

    public var displayName: String {
        if !title.isEmpty { return title }
        if let username, !username.isEmpty { return username }
        return "User \(id)"
    }

    enum CodingKeys: String, CodingKey {
        case id, uuid, title, username, thumb
        case isAdmin = "admin"
        case isProtected = "protected"
        case isRestricted = "restricted"
        case isGuest = "guest"
    }

    public init(
        id: Int,
        uuid: String,
        title: String,
        username: String? = nil,
        thumb: String? = nil,
        isAdmin: Bool = false,
        isProtected: Bool = false,
        isRestricted: Bool = false,
        isGuest: Bool = false
    ) {
        self.id = id
        self.uuid = uuid
        self.title = title
        self.username = username
        self.thumb = thumb
        self.isAdmin = isAdmin
        self.isProtected = isProtected
        self.isRestricted = isRestricted
        self.isGuest = isGuest
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        id = try c.decode(Int.self, forKey: .id)
        uuid = try c.decode(String.self, forKey: .uuid)
        title = try c.decodeIfPresent(String.self, forKey: .title) ?? ""
        username = try c.decodeIfPresent(String.self, forKey: .username)
        thumb = try c.decodeIfPresent(String.self, forKey: .thumb)
        isAdmin = try c.decodeIfPresent(Bool.self, forKey: .isAdmin) ?? false
        isProtected = try c.decodeIfPresent(Bool.self, forKey: .isProtected) ?? false
        isRestricted = try c.decodeIfPresent(Bool.self, forKey: .isRestricted) ?? false
        isGuest = try c.decodeIfPresent(Bool.self, forKey: .isGuest) ?? false
    }
}

/// Client-direct Plex Home profile listing and switching (`plex.tv/api/v2/home/users`).
public enum PlexHomeClient {
    private struct UsersResponse: Decodable {
        let users: [HomeUser]
    }

    private struct SwitchResponse: Decodable {
        let id: Int
        let uuid: String
        let username: String?
        let title: String?
        let thumb: String?
        let authToken: String
    }

    /// `GET https://plex.tv/api/v2/home/users`.
    public static func users(_ ctx: PlexContext, token: String) async throws(PlexError) -> [HomeUser] {
        let op = "List Plex Home users"
        let url = try PlexURL.make(ctx.endpoints.plexTV, path: "/api/v2/home/users", operation: op)
        let response = try await ctx.send(op, .get, url: url, token: token)
        let decoder = JSONDecoder()
        if let wrapped = try? decoder.decode(UsersResponse.self, from: response.body) {
            return wrapped.users
        }
        do {
            return try decoder.decode([HomeUser].self, from: response.body)
        } catch {
            throw .decoding(operation: op, url: url.absoluteString, reason: String(describing: error))
        }
    }

    /// `POST https://plex.tv/api/v2/home/users/{uuid}/switch` (with optional PIN).
    public static func switchUser(
        _ ctx: PlexContext,
        token: String,
        userUUID: String,
        pin: String? = nil
    ) async throws(PlexError) -> PlexSession {
        let op = "Switch Plex Home user"
        var items: [(String, String)] = []
        if let pin {
            let trimmed = pin.trimmingCharacters(in: .whitespacesAndNewlines)
            if !trimmed.isEmpty {
                items.append(("pin", trimmed))
            }
        }
        let path = "/api/v2/home/users/\(PlexURL.encodePathSegment(userUUID))/switch"
        let url = try PlexURL.make(ctx.endpoints.plexTV, path: path, items: items, operation: op)
        let switched = try await ctx.json(op, .post, url: url, as: SwitchResponse.self, token: token)
        let user = PlexUser(
            id: switched.id,
            uuid: switched.uuid,
            username: switched.username ?? switched.title ?? switched.uuid,
            title: switched.title ?? switched.username ?? switched.uuid,
            thumb: switched.thumb
        )
        return PlexSession(user: user, token: switched.authToken)
    }
}
