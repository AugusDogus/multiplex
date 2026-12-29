import Foundation

/// Someone on a Watch Together lobby's list: everyone invited, whether or not they have arrived.
public struct LobbyParticipant: Sendable, Equatable, Identifiable {
    public enum Status: Sendable, Equatable {
        case inLobby
        case watching
        case invited

        public var label: String {
            switch self {
            case .inLobby: "In lobby"
            case .watching: "Watching"
            case .invited: "Invited"
            }
        }
    }

    public let id: String
    public let name: String
    public let thumb: String?
    public let isLocal: Bool
    public let isHost: Bool
    public let status: Status
    /// Whether their player has buffered enough, on every device they are here with. `nil` until they say.
    public let isReady: Bool?

    /// How they are doing, for the lobby's list.
    public var standing: String { status == .inLobby && isReady == true ? WatchTogetherCopy.seatReady : status.label }
}

public enum LobbyRoster {
    /// Official Plex clients name themselves in SyncPlay with a JSON object; Multiplex uses the
    /// account's username.
    private struct PlexSeatName: Decodable { let userID: String }

    /// The room's invited users in Plex order (host first), marked by who is connected, then
    /// anyone connected Plex did not list. The local viewer is always in the lobby.
    public static func participants(room: Room, seats: [Seat], isPlaying: Bool = false, localUser: PlexUser, friends: [PlexFriend] = []) -> [LobbyParticipant] {
        let friendsByID = Dictionary(friends.map { ($0.id, $0) }) { first, _ in first }
        let connected = isPlaying ? LobbyParticipant.Status.watching : .inLobby
        var unmatched = seats
        var list = room.users.map { user in
            let isLocal = user.id == localUser.id
            let friend = friendsByID[user.id]
            let names = Set(
                [user.title, friend?.username, friend?.title, isLocal ? localUser.username : nil]
                    .compactMap { $0.map(matchable) }
                    .filter { !$0.isEmpty }
            )
            // One person can be here on several devices.
            let isTheirs = { (seat: Seat) in names.contains(matchable(seat.username)) || plexUserID(seat) == user.id }
            let devices = unmatched.filter(isTheirs)
            unmatched.removeAll(where: isTheirs)
            return LobbyParticipant(
                id: "user-\(user.id)",
                name: user.title.isEmpty ? (friend?.displayName ?? "User \(user.id)") : user.title,
                thumb: friend?.thumb ?? (isLocal ? localUser.thumb : nil),
                isLocal: isLocal,
                isHost: WatchTogether.isHost(of: room, userID: user.id),
                status: isLocal || !devices.isEmpty ? connected : .invited,
                isReady: isReady(on: devices)
            )
        }
        while let seat = unmatched.first {
            let devices = unmatched.filter { $0.isSeat(of: seat.username) }
            unmatched.removeAll { $0.isSeat(of: seat.username) }
            let isLocal = seat.isSeat(of: localUser.username)
            if isLocal, list.contains(where: \.isLocal) { continue }
            let friend = plexUserID(seat).flatMap { friendsByID[$0] }
            list.append(LobbyParticipant(
                id: "seat-\(seat.username)",
                name: friend?.displayName ?? (isLocal ? localUser.title : seat.username),
                thumb: friend?.thumb,
                isLocal: isLocal,
                isHost: false,
                status: connected,
                isReady: isReady(on: devices)
            ))
        }
        return list
    }

    private static func isReady(on devices: [Seat]) -> Bool? {
        guard let waiting = devices.first(where: { $0.isReady != true }) else { return devices.isEmpty ? nil : true }
        return waiting.isReady
    }

    /// Rooms name people by display name and SyncPlay by username, which often differ only in case,
    /// spaces and punctuation (`Viewer 1`, `viewer1`).
    private static func matchable(_ name: String) -> String {
        String(name.lowercased().filter { $0.isLetter || $0.isNumber })
    }

    private static func plexUserID(_ seat: Seat) -> Int? {
        guard seat.username.hasPrefix("{"),
              let name = try? JSONDecoder().decode(PlexSeatName.self, from: Data(Seat.bare(seat.username).utf8))
        else { return nil }
        return Int(name.userID)
    }

    /// The lobby's status line, in the words every app uses: who Start still waits for, else who has
    /// not come yet. `needsRejoin` is whether this device's player was closed, so it cannot get ready.
    public static func hint(participants: [LobbyParticipant], isHost: Bool, needsRejoin: Bool = false, isPlaying: Bool) -> String {
        if isPlaying { return "Playing now. Join to catch up." }
        if needsRejoin { return "Join to open the player again." }
        guard isHost else { return WatchTogetherCopy.waitingForHost }
        let missing = participants.filter { $0.status == .invited }
        let here = participants.filter { $0.status != .invited }
        let waiting = here.filter { $0.isReady != true }
        func named(_ people: [LobbyParticipant]) -> String {
            people.map { $0.isLocal ? "you" : $0.name }.joined(separator: " and ")
        }
        if waiting.count > 1, waiting.count == here.count { return "Waiting for everyone to buffer" }
        if waiting.count > 2 { return "Waiting for \(waiting.count) viewers to buffer" }
        if !waiting.isEmpty { return "Waiting for \(named(waiting)) to buffer" }
        if participants.count <= 1 { return "Nobody else is invited yet. Invite friends, or start alone." }
        if missing.isEmpty { return "Everyone you invited is ready. Start when you like." }
        let who = missing.count > 2 ? "\(missing.count) friends have" : "\(named(missing)) \(missing.count == 1 ? "has" : "have")"
        return "\(who) not joined yet. You can start without them."
    }
}

/// Whether Play Next and Add to Queue apply to an item right now.
public enum QueueAction {
    /// The queue takes more of what is playing, from the same server. A room plays its own title only.
    public static func isAvailable(for item: MediaItem, playing: MediaItem?, isPlayingFromServer: Bool, isInRoom: Bool) -> Bool {
        guard let playing, isPlayingFromServer, !isInRoom else { return false }
        switch playing.playable {
        case .audio: return ["track", "album"].contains(item.type)
        case .video: return ["movie", "show", "season", "episode", "clip"].contains(item.type)
        case .image, .live, nil: return false
        }
    }
}

/// The lock screen, Control Center and headphone buttons. They drive this device's player directly.
public enum RemoteControls {
    /// Only music outside a room has them. In a room they would move this viewer alone, and Next
    /// steps through a music queue a video does not have.
    public static func areAvailable(for item: MediaItem, isInRoom: Bool) -> Bool {
        item.playable == .audio && !isInRoom
    }
}
