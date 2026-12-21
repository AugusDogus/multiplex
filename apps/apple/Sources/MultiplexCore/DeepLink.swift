import Foundation

/// Incoming custom scheme (`multiplex://room/<id>`) or Universal Link
/// (`https://multiplex.gg/r/<id>`, `https://multiplex.gg/room/<id>`, or `https://multiplex.gg/watch/<id>`).
public enum MultiplexDeepLink: Sendable, Equatable, Hashable {
    case room(id: String)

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

    /// Canonical shareable Universal Link for a Watch Together room (`https://multiplex.gg/r/<id>`).
    public static func inviteURL(forRoomID id: String) -> URL? {
        let trimmed = id.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return nil }
        var components = URLComponents()
        components.scheme = "https"
        components.host = "multiplex.gg"
        components.path = "/r/\(trimmed)"
        return components.url
    }

    /// Shareable invite string for copying to the clipboard: canonical Universal Link when
    /// encodable, falling back to the trimmed room code.
    public static func inviteText(forRoomID id: String) -> String? {
        let trimmed = id.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return nil }
        return inviteURL(forRoomID: trimmed)?.absoluteString ?? trimmed
    }
}
