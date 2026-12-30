import Foundation

/// The name a seat joins SyncPlay with: `{"userID":"81","deviceIdentifier":...}`, as in Plex's own
/// apps, which show nobody who joined under another kind of name. Older versions of Multiplex joined
/// with the account's username. Never text for a viewer: `LobbyRoster` says what people are called.
public enum SeatName {
    private struct Joining: Encodable {
        let userID: String
        let deviceIdentifier: String
        let deviceName: String
    }

    private struct Joined: Decodable {
        let userID: Int?
        let deviceName: String?

        enum CodingKeys: CodingKey { case userID, deviceName }

        init(from decoder: any Decoder) throws {
            let c = try decoder.container(keyedBy: CodingKeys.self)
            userID = (try? c.decode(String.self, forKey: .userID)).map { Int($0) } ?? (try? c.decode(Int.self, forKey: .userID))
            deviceName = try? c.decode(String.self, forKey: .deviceName)
        }
    }

    /// The name this device joins with.
    public static func of(userID: Int, identity: ClientIdentity) throws(PlexError) -> String {
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.sortedKeys, .withoutEscapingSlashes]
        do {
            let name = Joining(userID: String(userID), deviceIdentifier: identity.clientIdentifier, deviceName: "\(identity.product) \(identity.platform)")
            return String(decoding: try encoder.encode(name), as: UTF8.self)
        } catch {
            throw .decoding(operation: "Join Watch Together room", url: "syncplay", reason: "could not encode this device's name: \(error)")
        }
    }

    /// Whether `name` is of that kind, even if it cannot be read.
    static func isStructured(_ name: String) -> Bool { name.hasPrefix("{") }

    /// The Plex account in `name`, if it says.
    static func account(_ name: String) -> Int? { read(name)?.userID }

    /// Whether the seat goes on to the next episode by itself, as every app of ours does. They join as
    /// "Multiplex iOS", "Multiplex Web" and so on, and consoles as "Multiplex".
    static func goesOn(_ name: String) -> Bool {
        guard let app = read(name)?.deviceName else { return false }
        return app == "Multiplex" || app.hasPrefix("Multiplex ")
    }

    private static func read(_ name: String) -> Joined? {
        guard isStructured(name) else { return nil }
        return try? JSONDecoder().decode(Joined.self, from: Data(Seat.bare(name).utf8))
    }
}
