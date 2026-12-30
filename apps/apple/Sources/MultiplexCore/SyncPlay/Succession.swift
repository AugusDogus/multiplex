import Foundation

/// Going on to the next episode together. A room's item never changes, so the next episode needs a room
/// of its own: one seat makes it, inviting the same people, and the others find it among their rooms.
/// Every seat works out by itself, from what all of them see, who does what. All apps have to agree, so the
/// rules are in `spec/conformance/README.md` and their cases in `succession.vectors.json`.
public enum Succession {
    /// The room to go on in, and those made for the same people at the same moment, which everybody leaves.
    public struct Found: Sendable, Equatable {
        public let first: Room?
        public let twins: [Room]
    }

    /// The other seats that go on by themselves. Other apps stay, and come through their invitation.
    public static func others(_ names: [String], own: String) -> [String] {
        names.filter { $0 != own && SeatName.goesOn($0) }
    }

    /// When it is this seat's turn to act for all: 0 is first, and whoever comes later only steps in for one
    /// that did not. The room's host goes first, since the people in it are their friends.
    public static func turn(_ names: [String], own: String, host: Int?) -> Int {
        func rank(_ name: String) -> Int { host != nil && SeatName.account(name) == host ? 0 : 1 }
        return others(names, own: own).count { rank($0) != rank(own) ? rank($0) < rank(own) : $0 < own }
    }

    /// The room among `rooms` in which the people of `current` go on with `source`. Plex lists only rooms this
    /// viewer is invited to; one left over from another evening is older than the one they are in.
    public static func find(in rooms: [Room], after current: Room, source: SourceURI, own: Int) -> Found {
        let known = Set(current.users.map(\.id) + [own] + [current.hostID].compactMap(\.self))
        let found = rooms.filter { room in
            let isNewer = room.startsAt.flatMap { made in current.startsAt.map { made >= $0 } } ?? true
            return room.id != current.id && room.source == source && isNewer
        }.sorted { ($0.startsAt ?? 0, $0.id) < ($1.startsAt ?? 0, $1.id) }
        let theirs = found.filter { room in room.hostID.map(known.contains) ?? false }
        // Whoever was invited after this seat opened the room is not known here, but makes rooms too.
        let first = theirs.first ?? found.first
        return Found(first: first, twins: theirs.filter { $0.id != first?.id })
    }

    /// Whether everybody who was `awaited` sits here, and all who go on by themselves can play.
    public static func isComplete(_ seats: [Seat], own: String, awaited: [String]) -> Bool {
        let here = seats.filter { $0.username != own && SeatName.goesOn($0.username) }
        return here.allSatisfy { $0.isReady == true } && awaited.allSatisfy { name in here.contains { $0.isSeat(of: name) } }
    }
}
