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

/// Client-direct Plex friends directory (`GET https://plex.tv/api/users`, XML).
public enum FriendsClient {
    /// Fetches and parses `<User id="..." title="..." username="..." thumb="..." />` entries.
    public static func list(_ ctx: PlexContext, token: String) async throws(PlexError) -> [PlexFriend] {
        let op = "List Plex friends"
        let url = try PlexURL.make(ctx.endpoints.plexTV, path: "/api/users", operation: op)
        let response = try await ctx.send(op, .get, url: url, token: token, accept: "application/xml, text/xml")
        let xml = String(decoding: response.body, as: UTF8.self)
        return parseUsersXML(xml)
    }

    /// Deterministic pure-Swift XML parser for Plex `/api/users` `<User ... />` elements.
    public static func parseUsersXML(_ xml: String) -> [PlexFriend] {
        var friends: [PlexFriend] = []
        var seenIDs: Set<Int> = []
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
            if let rawID = attrs["id"], let id = Int(rawID), !seenIDs.contains(id) {
                seenIDs.insert(id)
                let title = attrs["title"] ?? ""
                let username = attrs["username"].flatMap { $0.isEmpty ? nil : $0 }
                let thumb = attrs["thumb"].flatMap { $0.isEmpty ? nil : $0 }
                friends.append(PlexFriend(id: id, title: title, username: username, thumb: thumb))
            }
            searchStart = xml.index(after: tagEnd)
        }

        return friends.sorted { lhs, rhs in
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
