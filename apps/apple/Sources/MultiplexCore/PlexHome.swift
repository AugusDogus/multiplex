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
    /// plex.tv answers with `{"users":[...]}` or the bare list, depending on the version of its API.
    private struct UsersResponse: Decodable {
        let users: Listing<HomeUser>

        enum CodingKeys: CodingKey { case users }

        init(from decoder: Decoder) throws {
            users = if let answer = try? decoder.container(keyedBy: CodingKeys.self) {
                try answer.decode(Listing<HomeUser>.self, forKey: .users)
            } else {
                try Listing(from: decoder)
            }
        }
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
        return try await ctx.json(op, url: url, as: UsersResponse.self, token: token).users.elements
    }

    /// `POST https://plex.tv/api/v2/home/users/{uuid}/switch` (with optional PIN). A supplied PIN
    /// must be exactly 4 digits; plex.tv refusing it (HTTP 401/403) is `homePinRejected`.
    public static func switchUser(
        _ ctx: PlexContext,
        token: String,
        userUUID: String,
        pin: String? = nil,
        profileName: String? = nil
    ) async throws(PlexError) -> PlexSession {
        let op = "Switch Plex Home user"
        var items: [(String, String)] = []
        if let pin {
            guard let valid = HomePin.normalized(pin) else { throw .homePinMalformed }
            items.append(("pin", valid))
        }
        let path = "/api/v2/home/users/\(PlexURL.encodePathSegment(userUUID))/switch"
        let url = try PlexURL.make(ctx.endpoints.plexTV, path: path, items: items, operation: op)
        let switched: SwitchResponse
        do throws(PlexError) {
            switched = try await ctx.json(op, .post, url: url, as: SwitchResponse.self, token: token)
        } catch let .httpStatus(_, _, status) where pin != nil && (status == 401 || status == 403) {
            throw .homePinRejected(profile: profileName ?? "this profile")
        } catch {
            throw error
        }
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

/// Plex Home profile PINs: exactly four ASCII digits.
public enum HomePin {
    public static let length = 4

    /// The trimmed PIN when it is exactly four digits, otherwise `nil`.
    public static func normalized(_ raw: String) -> String? {
        let trimmed = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard trimmed.count == length, trimmed.unicodeScalars.allSatisfy({ ("0"..."9").contains($0) }) else { return nil }
        return trimmed
    }
}
