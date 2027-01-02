import Foundation

/// Watch Together room rules shared by the iPhone, iPad and Apple TV shells, matching Web and
/// Desktop: anyone starts the room and nobody is waited for, as in Plex's own apps. The room's
/// creator is the host, who alone can invite. Whoever leaves takes out only themselves.
public enum WatchTogether {
    /// Whether `userID` hosts `room` (live Plex says who made it; otherwise the first user is the host).
    public static func isHost(of room: Room, userID: Int) -> Bool {
        room.hostID == userID
    }

    /// Where Start plays the room from: where this player is, or where the room is while the video
    /// loads here, so that starting early never sends the others back.
    public static func startPositionMs(player: PlayerReading?, room: SyncplayMachine, nowMs: UInt64) -> UInt64 {
        guard let player, !player.isLoading else { return room.projectedPositionMs(at: nowMs) }
        return player.positionMs
    }

    /// Rooms to list on Home: what Plex returned, led by the active room when Plex left it out.
    /// Its card is the way back into a room whose player was closed, so it never drops off.
    public static func listedRooms(_ loaded: [Room], active: Room?) -> [Room] {
        guard let active, !loaded.contains(where: { $0.id == active.id }) else { return loaded }
        return [active] + loaded
    }

    /// Finds the server and item key a room plays across every discovered server. Fails with
    /// `roomMediaUnavailable` when the room names no media or a server this account cannot reach.
    public static func resolveSource(of room: Room, in servers: [VerifiedServer]) -> Result<(server: VerifiedServer, source: SourceURI), PlexError> {
        guard let source = room.source else {
            return .failure(.roomMediaUnavailable(room: room.title, reason: "the room does not say what it is playing"))
        }
        guard let server = servers.first(where: { $0.machineIdentifier == source.machineIdentifier }) else {
            return .failure(.roomMediaUnavailable(
                room: room.title,
                reason: "it plays from a Plex server this account cannot reach"
            ))
        }
        return .success((server, source))
    }
}

/// User-facing Watch Together copy. Only real Plex capabilities are described: friends are
/// invited through Plex, never through a Multiplex link.
public enum WatchTogetherCopy {
    public static let title = "Watch Together"
    public static let inviteFriends = "Invite Friends"
    public static let noFriends = "Add Plex friends at plex.tv to invite them to Watch Together."
    /// Badge on a room card, so rooms never read as ordinary Continue Watching tiles.
    public static let badge = "Together"
    public static let joining = "Joining"
    public static let noRooms = "Not in a Watch Together room. Start one from any movie or episode, or join an active room from Home."
    public static let waitingForViewers = "Waiting for viewers to join this room."
    public static let start = "Start"
    public static let createRoom = "Create room"
    public static let copyRoomLink = "Copy Room Link"
    /// Read-only roster status from each seat's automatic SyncPlay `Set.ready` signal.
    public static let seatReady = "Ready"
    public static let seatBuffering = "Buffering"
    public static let seatJoining = "Joining"
    public static let leave = "Leave Room"
    public static let reconnect = "Reconnect"
    public static let reconnecting = "Reconnecting"
    public static let inSync = "In sync"
    public static let gathering = "Starts when the others are here"
    /// Goes after the others to the next episode.
    public static let follow = "Follow"
    public static let catchingUp = "Catching up"
    public static let easingBack = "Easing back"
    public static let connected = "SyncPlay connected"
    public static let disconnectedHint = "Lost the connection to the room. Playback stays where it is; reconnect to sync again, or leave the room."

    /// What the lobby says once the others have gone on. `someoneStayed` is whether anybody else is still here.
    public static func goneOn(to next: MediaItem, someoneStayed: Bool) -> String {
        "\(someoneStayed ? "Others" : "The others") have gone on to \(next.episodeCode ?? next.title)."
    }

    /// `Create room`, or `Invite 2` once somebody is picked.
    public static func createRoom(inviting count: Int) -> String {
        count > 0 ? "Invite \(count)" : createRoom
    }

    /// `Invite` or `Invite 2` for the in-room picker.
    public static func sendInvites(count: Int) -> String {
        count > 0 ? "Invite \(count)" : "Invite"
    }

    /// Confirmation after `POST /rooms/{id}/invite` succeeds.
    public static func invited(_ count: Int) -> String {
        count == 1 ? "Invited 1 friend" : "Invited \(count) friends"
    }

    /// Short status for the room header: `In sync`, `Reconnecting`, or the disconnect reason.
    public static func disconnected(reason: String?) -> String {
        guard let reason, !reason.isEmpty else { return "Disconnected" }
        return "Disconnected (\(reason))"
    }

    /// Concise subtitle for a room card on Home: `"Augie"`, `"Augie and Sam"`, or `"Augie and 2 others"`.
    public static func participantsSummary(for users: [RoomUser]) -> String {
        let names = users.map { $0.title.trimmingCharacters(in: .whitespacesAndNewlines) }.filter { !$0.isEmpty }
        switch names.count {
        case 0: return title
        case 1: return names[0]
        case 2: return "\(names[0]) and \(names[1])"
        default: return "\(names[0]) and \(names.count - 1) others"
        }
    }
}

/// Every Apple screen named in `spec/conformance/parity.contract.json` (`screens.apple`).
public enum AppleScreen: String, CaseIterable, Sendable {
    case signIn = "sign-in"
    case home
    case library
    case roomsEmpty = "rooms-empty"
    case roomsActive = "rooms-active"
    case detailsMovie = "details-movie"
    case detailsShow = "details-show"
    case playerSolo = "player-solo"
    case playerRoom = "player-room"
    case search
    case settings
}

/// Fixed copy each Apple screen renders, so parity tests can sweep it for banned strings.
public enum AppleScreenCopy {
    public static let playback = "Playback"
    public static let about = "About Multiplex"
    public static let notAffiliated = "Multiplex is not affiliated with or endorsed by Plex."
    public static let sourceAddress = "github.com/AugusDogus/multiplex"
    public static let welcome = "Welcome to Multiplex"
    public static let welcomeDetail = "Sign in with your Plex account to continue"
    public static let signInButton = "Sign in with Plex"
    public static let linkWaiting = "Waiting for plex.tv"
    public static let signInWaiting = "Waiting for Plex sign-in"
    public static let signInRequesting = "Connecting to Plex"
    public static let searchPrompt = "Search"
    public static let recent = "Recent"
    public static let clear = "Clear"
    public static let browse = "Browse"
    public static let settings = "Settings"
    public static let switchProfile = "Switch Profile"
    public static let server = "Server"
    public static let downloads = "Downloads"
    public static let watchlist = "Watchlist"
    public static let watchlistEmpty = "Nothing on your Watchlist. Add a movie or show from its menu and it shows up here."
    public static let signOut = "Sign Out"
    public static let signOutQuestion = "Sign out of Multiplex?"

    /// What signing out takes along, and what it leaves.
    public static func signOutDetail(user: String?) -> String {
        "Finished downloads stay on this device and are back when \(user ?? "you") \(user == nil ? "sign" : "signs") in again. Unfinished ones start over. Recent searches are cleared."
    }
    public static let offline = "Offline, waiting to reconnect"
    public static let homePinPrompt = "4-digit PIN"
    public static let homePinHint = "Enter the profile's 4-digit PIN."

    /// `plex.tv/link`: where the sign-in code is entered, as people type it.
    public static func linkAddress(_ link: URL) -> String {
        "\(link.host ?? "plex.tv")\(link.path)"
    }

    public static func linkPrompt(address: String) -> String { "Enter this code at \(address)" }

    /// Says that the code is copied, so it only needs pasting once the page opens.
    public static func linkButton(address: String) -> String { "Copy code & open \(address)" }

    public static func strings(for screen: AppleScreen) -> [String] {
        switch screen {
        case .signIn:
            ["Multiplex", welcome, welcomeDetail, signInButton, signInWaiting, signInRequesting, linkWaiting, linkPrompt(address: "plex.tv/link"), linkButton(address: "plex.tv/link")] + ReachCopy.all
        case .home:
            [
                "Home", WatchTogetherCopy.title, WatchTogetherCopy.badge, WatchTogetherCopy.joining, "Continue Watching", "Watchlist",
                "Resume", "Start Over", "Details", "Remove from Continue Watching", offline,
            ]
        case .library:
            ["Pinned Libraries", MediaFormat.itemCount(0), MediaFormat.itemCount(1), MediaFormat.itemCount(42)]
                + LibraryTab.allCases.flatMap { [$0.label, $0.emptyMessage] }
        case .roomsEmpty:
            [WatchTogetherCopy.noRooms, WatchTogetherCopy.noFriends]
        case .roomsActive:
            [
                WatchTogetherCopy.createRoom, WatchTogetherCopy.copyRoomLink, "Invite", "Leave", "Join", "Participants",
                LobbyParticipant.Status.inLobby.label, LobbyParticipant.Status.invited.label,
                WatchTogetherCopy.inviteFriends, WatchTogetherCopy.noFriends, WatchTogetherCopy.waitingForViewers,
                WatchTogetherCopy.start, WatchTogetherCopy.follow, WatchTogetherCopy.seatReady,
                WatchTogetherCopy.seatBuffering, WatchTogetherCopy.seatJoining, WatchTogetherCopy.leave, WatchTogetherCopy.reconnect,
                WatchTogetherCopy.reconnecting, WatchTogetherCopy.inSync, WatchTogetherCopy.connected,
                WatchTogetherCopy.disconnectedHint, WatchTogetherCopy.disconnected(reason: nil),
                WatchTogetherCopy.invited(1), WatchTogetherCopy.invited(3), WatchTogetherCopy.sendInvites(count: 2),
            ]
        case .detailsMovie:
            [
                "Play", "Resume", "Share", "About", "Cast & Crew", WatchTogetherCopy.title, "Play Next", "Add to Queue", "Add to Playlist",
                "Add to Watchlist", "Remove from Watchlist", "Mark Watched", "Mark Unwatched", "Download", "Get Info",
                MediaFormat.duration(ms: 8_640_000) ?? "",
            ]
        case .detailsShow:
            [
                "Seasons", MediaFormat.count(2, "season") ?? "", MediaFormat.count(5, "episode") ?? "",
                WatchTogetherCopy.title, MediaFormat.episodeCode(season: 1, episode: 1) ?? "",
                MediaFormat.remaining(durationMs: 2_700_000, viewOffsetMs: 0) ?? "", "Watched", "Mark Watched", "Mark Unwatched",
            ]
        case .playerSolo:
            [WatchTogetherCopy.title, WatchTogetherCopy.createRoom(inviting: 0), WatchTogetherCopy.createRoom(inviting: 2), "LIVE", "Quality", "Playback Speed", "Audio Stream", "Subtitles", "Auto Play", "Skip Intro", "Skip Credits", "Up Next"]
        case .playerRoom:
            [
                WatchTogetherCopy.inSync, WatchTogetherCopy.gathering, WatchTogetherCopy.catchingUp, WatchTogetherCopy.easingBack,
                WatchTogetherCopy.reconnecting, WatchTogetherCopy.disconnected(reason: nil), WatchTogetherCopy.reconnect,
                WatchTogetherCopy.leave, WatchTogetherCopy.inviteFriends,
            ]
        case .search:
            [searchPrompt, recent, clear, browse]
        case .settings:
            [settings, playback, about, "Plex Pass", "Plex Account", "Plex Billing", "Sign Out", homePinPrompt, homePinHint, switchProfile, server]
        }
    }
}
