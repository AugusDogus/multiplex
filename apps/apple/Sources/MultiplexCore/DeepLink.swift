import Foundation

/// Incoming custom scheme (`multiplex://room/<id>`) or Universal Link on `multiplex.gg`
/// (`/r/<id>`, `/room/<id>` or `/watch/<id>`). Friends are invited through Plex
/// (`POST /rooms/{id}/invite`); `webURL` only brings someone already invited to the lobby.
public enum MultiplexDeepLink: Sendable, Equatable, Hashable {
    case room(id: String)

    /// The link Copy Room Link copies; it opens the room in the app on a device that has it.
    public var webURL: URL? {
        switch self {
        case let .room(id): URL(string: "https://multiplex.gg/room/\(PlexURL.encodePathSegment(id))")
        }
    }

    public init?(url: URL) {
        guard let components = URLComponents(url: url, resolvingAgainstBaseURL: true),
              let scheme = components.scheme?.lowercased()
        else { return nil }

        let host = components.host?.lowercased() ?? ""
        let segments = components.path
            .split(separator: "/")
            .map(String.init)
            .filter { !$0.isEmpty }

        if scheme == "multiplex" {
            if host == "room", let roomID = segments.first, !roomID.isEmpty {
                self = .room(id: roomID)
                return
            }
            if host.isEmpty, segments.count >= 2, segments[0].lowercased() == "room", !segments[1].isEmpty {
                self = .room(id: segments[1])
                return
            }
            return nil
        }

        if scheme == "https" {
            guard host == "multiplex.gg" || host == "www.multiplex.gg" else { return nil }
            if segments.count >= 2,
               segments[0].lowercased() == "r" || segments[0].lowercased() == "room" || segments[0].lowercased() == "watch",
               !segments[1].isEmpty {
                self = .room(id: segments[1])
                return
            }
            return nil
        }

        return nil
    }
}
