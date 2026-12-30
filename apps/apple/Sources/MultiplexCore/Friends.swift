import Foundation

/// A Plex friend or shared-server user returned by `GET https://plex.tv/api/users`.
public struct PlexFriend: Sendable, Equatable, Hashable, Identifiable {
    public let id: Int
    public let title: String
    public let username: String?
    public let thumb: String?

    public var displayName: String {
        if !title.isEmpty { return title }
        if let username, !username.isEmpty { return username }
        return "User \(id)"
    }

    public init(id: Int, title: String, username: String? = nil, thumb: String? = nil) {
        self.id = id
        self.title = title
        self.username = username
        self.thumb = thumb
    }
}

/// Client-direct Plex friends directory for Watch Together invites: shared-server users from
/// `GET https://plex.tv/api/users` (XML) merged with Plex Community friends
/// (`POST https://community.plex.tv/api`, GraphQL `allFriendsV2`).
public enum FriendsClient {
    static let communityQuery =
        "query GetAllFriends { allFriendsV2 { user { avatar displayName id username idRaw } createdAt } }"

    /// Every friend from both directories, deduplicated by numeric Plex user ID, without Plex
    /// Home Guest users. Either directory may fail on its own; the other still answers. Only
    /// when both fail is the shared-users error thrown.
    public static func list(_ ctx: PlexContext, token: String) async throws(PlexError) -> [PlexFriend] {
        // Sequential on purpose: requests stay in a deterministic order (shared users first).
        let sharedResult = await capture { () async throws(PlexError) in try await sharedUsers(ctx, token: token) }
        let communityResult = await capture { () async throws(PlexError) in try await communityFriends(ctx, token: token) }
        switch (sharedResult, communityResult) {
        case let (.success(users), .success(friends)):
            return merge(users.friends, friends, excludingIDs: users.guestIDs)
        case let (.success(users), .failure(error)):
            if case .cancelled = error { throw error }
            return users.friends
        case let (.failure(error), .success(friends)):
            if case .cancelled = error { throw error }
            return merge([], friends, excludingIDs: [])
        case let (.failure(error), .failure):
            throw error
        }
    }

    /// Shared-server users (`GET /api/users`, XML), plus the IDs of Plex Home Guest users that
    /// were left out so the merge can drop them from every source.
    static func sharedUsers(_ ctx: PlexContext, token: String) async throws(PlexError) -> (friends: [PlexFriend], guestIDs: Set<Int>) {
        let op = "List Plex friends"
        let url = try PlexURL.make(ctx.endpoints.plexTV, path: "/api/users", operation: op)
        let response = try await ctx.send(op, .get, url: url, token: token, accept: "application/xml, text/xml")
        let xml = String(decoding: response.body, as: UTF8.self)
        guard xml.contains("<MediaContainer") else {
            throw .decoding(operation: op, url: url.absoluteString, reason: "the answer is no list of users")
        }
        return parseUsers(xml)
    }

    /// Plex Community friends (`allFriendsV2`). Entries without a numeric `idRaw` cannot be
    /// matched to a Plex account and are skipped.
    public static func communityFriends(_ ctx: PlexContext, token: String) async throws(PlexError) -> [PlexFriend] {
        let op = "List Plex Community friends"
        let body: Data
        do {
            body = try JSONEncoder().encode(CommunityRequest(query: communityQuery, operationName: "GetAllFriends"))
        } catch {
            throw .encoding(operation: op, reason: String(describing: error))
        }
        let url = ctx.endpoints.community
        let response = try await ctx.json(op, .post, url: url, as: CommunityResponse.self, token: token, body: body)
        guard let entries = response.data?.allFriendsV2?.elements else {
            let reason = response.errors?.compactMap(\.message).first ?? "no allFriendsV2 data"
            throw .decoding(operation: op, url: url.absoluteString, reason: reason)
        }
        let friends = entries.compactMap { entry -> PlexFriend? in
            guard let user = entry.user, let id = user.idRaw, user.guest != true else { return nil }
            return PlexFriend(
                id: id,
                title: user.displayName ?? "",
                username: user.username.flatMap { $0.isEmpty ? nil : $0 },
                thumb: user.avatar.flatMap { $0.isEmpty ? nil : $0 }
            )
        }
        return sorted(dedupe(friends))
    }

    /// Merges both directories by numeric user ID. Shared-server entries win; Community entries
    /// fill a missing title, username or avatar. IDs in `excludingIDs` (Home Guests) are dropped.
    public static func merge(_ shared: [PlexFriend], _ community: [PlexFriend], excludingIDs: Set<Int>) -> [PlexFriend] {
        var byID: [Int: PlexFriend] = [:]
        var order: [Int] = []
        for friend in shared + community where !excludingIDs.contains(friend.id) {
            if let existing = byID[friend.id] {
                byID[friend.id] = PlexFriend(
                    id: existing.id,
                    title: existing.title.isEmpty ? friend.title : existing.title,
                    username: existing.username ?? friend.username,
                    thumb: existing.thumb ?? friend.thumb
                )
            } else {
                byID[friend.id] = friend
                order.append(friend.id)
            }
        }
        return sorted(order.compactMap { byID[$0] })
    }

    /// Deterministic pure-Swift XML parser for Plex `/api/users` `<User ... />` elements.
    /// Plex Home Guest users (`guest="1"`) are left out.
    public static func parseUsersXML(_ xml: String) -> [PlexFriend] {
        parseUsers(xml).friends
    }

    static func parseUsers(_ xml: String) -> (friends: [PlexFriend], guestIDs: Set<Int>) {
        var friends: [PlexFriend] = []
        var guestIDs: Set<Int> = []
        var searchStart = xml.startIndex

        while searchStart < xml.endIndex,
              let tagStart = xml.range(of: "<User", range: searchStart..<xml.endIndex) {
            let afterName = tagStart.upperBound
            guard afterName < xml.endIndex else { break }
            let nextChar = xml[afterName]
            if nextChar != " " && nextChar != "\t" && nextChar != "\n" && nextChar != "\r" && nextChar != ">" && nextChar != "/" {
                searchStart = afterName
                continue
            }
            guard let tagEnd = findTagEnd(in: xml, from: afterName) else { break }
            let attrSlice = String(xml[afterName..<tagEnd])
            let attrs = parseAttributes(attrSlice)
            if let rawID = attrs["id"], let id = Int(rawID) {
                if isTrue(attrs["guest"]) {
                    guestIDs.insert(id)
                } else {
                    let title = attrs["title"] ?? ""
                    let username = attrs["username"].flatMap { $0.isEmpty ? nil : $0 }
                    let thumb = attrs["thumb"].flatMap { $0.isEmpty ? nil : $0 }
                    friends.append(PlexFriend(id: id, title: title, username: username, thumb: thumb))
                }
            }
            searchStart = xml.index(after: tagEnd)
        }

        return (sorted(dedupe(friends).filter { !guestIDs.contains($0.id) }), guestIDs)
    }

    private struct CommunityRequest: Encodable {
        let query: String
        let operationName: String
    }

    private struct CommunityResponse: Decodable {
        struct Payload: Decodable { let allFriendsV2: Listing<Entry>? }
        struct Entry: Decodable {
            let user: User?
            let createdAt: String?
        }
        struct User: Decodable {
            let idRaw: Int?
            let displayName: String?
            let username: String?
            let avatar: String?
            let guest: Bool?

            enum CodingKeys: String, CodingKey { case idRaw, displayName, username, avatar, guest }

            init(from decoder: Decoder) throws {
                let c = try decoder.container(keyedBy: CodingKeys.self)
                idRaw = c.decodeOptionalFlexibleInt(forKey: .idRaw)
                displayName = try c.decodeIfPresent(String.self, forKey: .displayName)
                username = try c.decodeIfPresent(String.self, forKey: .username)
                avatar = try c.decodeIfPresent(String.self, forKey: .avatar)
                guest = try c.decodeIfPresent(Bool.self, forKey: .guest)
            }
        }
        struct GraphQLError: Decodable { let message: String? }
        let data: Payload?
        let errors: [GraphQLError]?
    }

    private static func capture<T: Sendable>(
        _ work: () async throws(PlexError) -> T
    ) async -> Result<T, PlexError> {
        do throws(PlexError) {
            return .success(try await work())
        } catch {
            return .failure(error)
        }
    }

    private static func isTrue(_ value: String?) -> Bool {
        guard let value = value?.lowercased() else { return false }
        return value == "1" || value == "true"
    }

    /// Keeps the first entry for each user ID.
    private static func dedupe(_ friends: [PlexFriend]) -> [PlexFriend] {
        var seen: Set<Int> = []
        return friends.filter { seen.insert($0.id).inserted }
    }

    private static func sorted(_ friends: [PlexFriend]) -> [PlexFriend] {
        friends.sorted { lhs, rhs in
            let order = lhs.displayName.localizedCaseInsensitiveCompare(rhs.displayName)
            return order == .orderedSame ? lhs.id < rhs.id : order == .orderedAscending
        }
    }

    private static func findTagEnd(in xml: String, from start: String.Index) -> String.Index? {
        var quote: Character?
        var idx = start
        while idx < xml.endIndex {
            let ch = xml[idx]
            if let activeQuote = quote {
                if ch == activeQuote { quote = nil }
            } else if ch == "\"" || ch == "'" {
                quote = ch
            } else if ch == ">" {
                return idx
            }
            idx = xml.index(after: idx)
        }
        return nil
    }

    private static func parseAttributes(_ raw: String) -> [String: String] {
        var result: [String: String] = [:]
        var idx = raw.startIndex

        func skipWhitespace() {
            while idx < raw.endIndex, raw[idx].isWhitespace || raw[idx] == "/" {
                idx = raw.index(after: idx)
            }
        }

        while idx < raw.endIndex {
            skipWhitespace()
            guard idx < raw.endIndex else { break }
            let nameStart = idx
            while idx < raw.endIndex, !raw[idx].isWhitespace, raw[idx] != "=", raw[idx] != "/" {
                idx = raw.index(after: idx)
            }
            let name = String(raw[nameStart..<idx])
            skipWhitespace()
            guard idx < raw.endIndex, raw[idx] == "=" else {
                if idx < raw.endIndex { idx = raw.index(after: idx) }
                continue
            }
            idx = raw.index(after: idx)
            skipWhitespace()
            guard idx < raw.endIndex, raw[idx] == "\"" || raw[idx] == "'" else { continue }
            let quote = raw[idx]
            idx = raw.index(after: idx)
            let valueStart = idx
            while idx < raw.endIndex, raw[idx] != quote {
                idx = raw.index(after: idx)
            }
            let rawValue = String(raw[valueStart..<idx])
            if idx < raw.endIndex { idx = raw.index(after: idx) }
            if !name.isEmpty {
                result[name] = unescapeXML(rawValue)
            }
        }
        return result
    }

    private static func unescapeXML(_ value: String) -> String {
        value
            .replacingOccurrences(of: "&quot;", with: "\"")
            .replacingOccurrences(of: "&apos;", with: "'")
            .replacingOccurrences(of: "&#39;", with: "'")
            .replacingOccurrences(of: "&lt;", with: "<")
            .replacingOccurrences(of: "&gt;", with: ">")
            .replacingOccurrences(of: "&amp;", with: "&")
    }
}
