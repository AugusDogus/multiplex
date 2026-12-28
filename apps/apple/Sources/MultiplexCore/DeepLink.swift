import Foundation

/// A link into the app, as `spec/links.md` has it for every Multiplex app: a title or a collection
/// on `multiplex.gg` that names its server, or a Watch Together room (also `multiplex://room/<id>`).
/// Friends are invited through Plex (`POST /rooms/{id}/invite`); a room's link only brings someone
/// already invited to the lobby.
public enum MultiplexDeepLink: Sendable, Equatable, Hashable {
    case room(id: String)
    /// A rating key means nothing without its server. Older links have none, and open on the
    /// server being browsed.
    case item(ratingKey: String, server: String?)
    /// The same title, playing.
    case watch(ratingKey: String, server: String)
    case collection(ratingKey: String, title: String, server: String?)

    private static let host = "multiplex.gg"
    private static let titleLength = 120

    /// The link that opens `item` on `server` for anyone who can use that server.
    public static func to(_ item: MediaItem, on server: VerifiedServer) -> MultiplexDeepLink {
        item.type == "collection"
            ? .collection(ratingKey: item.ratingKey, title: item.title, server: server.machineIdentifier)
            : .item(ratingKey: item.ratingKey, server: server.machineIdentifier)
    }

    public var webURL: URL? {
        switch self {
        case let .room(id): Self.url("room", id, [])
        case let .item(key, server): Self.url("item", key, [("server", server)])
        case let .watch(key, server): Self.url("watch", key, [("server", server)])
        case let .collection(key, title, server): Self.url("collection", key, [("title", title), ("server", server)])
        }
    }

    private static func url(_ page: String, _ key: String, _ query: [(String, String?)]) -> URL? {
        let parameters = query.compactMap { name, value in value.map { "\(name)=\(PlexURL.encode($0))" } }
        let suffix = parameters.isEmpty ? "" : "?" + parameters.joined(separator: "&")
        return URL(string: "https://\(host)/\(page)/\(PlexURL.encodePathSegment(key))\(suffix)")
    }

    public init?(url: URL) {
        guard let components = URLComponents(url: url, resolvingAgainstBaseURL: true) else { return nil }
        let host = components.host?.lowercased() ?? ""
        let segments = components.path.split(separator: "/").map(String.init)
        switch components.scheme?.lowercased() {
        case "multiplex":
            // `multiplex://room/<id>`, or `multiplex:///room/<id>`.
            let path = host.isEmpty ? segments : [host] + segments
            guard path.count >= 2, path[0].lowercased() == "room" else { return nil }
            self = .room(id: path[1])
        case "https":
            guard host == Self.host || host == "www.\(Self.host)", segments.count >= 2 else { return nil }
            self.init(page: segments[0].lowercased(), path: segments, query: components.queryItems ?? [])
        default:
            return nil
        }
    }

    private init?(page: String, path: [String], query: [URLQueryItem]) {
        let names = query.first { $0.name == "server" }
        let server = names?.value.flatMap { Self.isKey($0) ? $0 : nil }
        // Leaving a damaged server out could open another title.
        guard names == nil || server != nil else { return nil }
        switch page {
        case "room", "r":
            self = .room(id: path[1])
        case "watch" where server == nil:
            self = .room(id: path[1])
        case "item", "watch", "collection":
            guard path.count == 2, Self.isKey(path[1]) else { return nil }
            switch (page, server) {
            case let ("watch", server?):
                self = .watch(ratingKey: path[1], server: server)
            case ("collection", _):
                let title = query.first { $0.name == "title" }?.value.map { String($0.prefix(Self.titleLength)) } ?? ""
                self = .collection(ratingKey: path[1], title: title.isEmpty ? "Collection" : title, server: server)
            default:
                self = .item(ratingKey: path[1], server: server)
            }
        default:
            return nil
        }
    }

    private static func isKey(_ text: String) -> Bool {
        (1...128).contains(text.utf8.count) && text.utf8.allSatisfy { byte in
            switch byte {
            case UInt8(ascii: "a")...UInt8(ascii: "z"), UInt8(ascii: "A")...UInt8(ascii: "Z"), UInt8(ascii: "0")...UInt8(ascii: "9"), UInt8(ascii: "_"), UInt8(ascii: "-"): true
            default: false
            }
        }
    }
}
