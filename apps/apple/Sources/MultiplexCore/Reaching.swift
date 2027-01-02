import Foundation

/// Why a signed-in account could not be opened. A sign-in that plex.tv refuses is none of these.
public enum ReachWhy: CaseIterable, Sendable {
    /// plex.tv does not answer, or only with an error. It says where the servers are.
    case plex, plexError
    /// The server does not answer, or only with an error.
    case server, serverError
    /// The server refuses the access token that plex.tv gives for it.
    case refused
    case noServers

    var words: String {
        switch self {
        case .plex: "It says where your servers are, and it does not answer. Check this device's network connection."
        case .plexError: "It says where your servers are, and it answers only with an error. It may work again soon."
        case .server: "It does not answer. It may be off, or on a network this device cannot get to."
        case .serverError: "It answers, but only with an error. It may still be starting."
        case .refused: "It refuses this sign-in. Its owner may have removed your access, or it cannot check with plex.tv right now."
        case .noServers: "This Plex account has no server yet. Add or share one at plex.tv."
        }
    }
}

/// What a player says while what it plays stands still for its server.
public struct PlayerWait: Sendable, Equatable {
    public enum GoingOn: Sendable, Equatable {
        case byItself, paused
        /// A Watch Together room plays on meanwhile.
        case whereTheRoomIs
    }

    /// The server's name, once it is known.
    public let server: String?
    /// `nil` when the server answers, and only its stream does not come.
    public let why: ReachWhy?
    /// "the video", "the music" or "the channel".
    public let what: String
    public let goingOn: GoingOn

    public init(server: String?, why: ReachWhy?, what: String, goingOn: GoingOn) {
        self.server = server
        self.why = why
        self.what = what
        self.goingOn = goingOn
    }

    public var words: String {
        var state = Reaching(server: server)
        state.failure = why.map { Unreached($0) }
        let next = switch goingOn {
        case .byItself: "goes on by itself from the same place."
        case .paused: "can go on from the same place. It stays paused until then."
        case .whereTheRoomIs: "goes on from where the room is."
        }
        return "\(state.title). \(state.why) \(why == nil ? "Once it comes" : "Once it is back"), \(what) \(next)"
    }
}

/// One of the account's servers, and whether it answered just now.
public struct ServerChoice: Sendable, Equatable, Identifiable {
    public let machineIdentifier: String
    public let name: String
    public let reachable: Bool

    public var id: String { machineIdentifier }

    public init(machineIdentifier: String, name: String, reachable: Bool) {
        self.machineIdentifier = machineIdentifier
        self.name = name
        self.reachable = reachable
    }

    public init(_ server: VerifiedServer, reachable: Bool) {
        self.init(machineIdentifier: server.machineIdentifier, name: server.name, reachable: reachable)
    }

    /// What its row says, given the server picked from the list.
    public func line(_ pick: ServerPick?) -> String {
        switch pick {
        case .opening(machineIdentifier): "Connecting to \(name)"
        case .failed(machineIdentifier): "That server is not reachable from here either."
        default: reachable ? "Reachable" : "Not reachable"
        }
    }
}

extension ServerSurvey {
    /// Every server of the account, and whether it says who it is.
    public var choices: [ServerChoice] {
        verified.map { ServerChoice($0, reachable: true) }
            + unreachable.map { ServerChoice(machineIdentifier: $0.machineIdentifier, name: $0.name, reachable: false) }
    }
}

/// The server picked from the list, by machine identifier: while it opens, or once it did not.
public enum ServerPick: Sendable, Equatable {
    case opening(String)
    case failed(String)
}

/// What kept a signed-in account from opening.
public struct Unreached: Sendable, Equatable {
    public let why: ReachWhy
    /// The server that was wanted, once it is known.
    public let server: ServerChoice?
    /// Every server of the account, as far as plex.tv said.
    public let servers: [ServerChoice]

    public init(_ why: ReachWhy, server: ServerChoice? = nil, servers: [ServerChoice] = []) {
        self.why = why
        self.server = server
        self.servers = servers
    }

    /// Another of the viewer's servers that answers, to offer in place of the one that does not.
    public var other: ServerChoice? {
        servers.first { $0.reachable && $0.id != server?.id }
    }

    /// What a failed request to plex.tv means; `nil` when it refused the sign-in itself.
    static func ofPlex(_ error: PlexError) -> Unreached? {
        switch error {
        case .httpStatus(_, _, 401): nil
        case .transport, .cancelled: Unreached(.plex)
        case .noServerFound: Unreached(.noServers)
        default: Unreached(.plexError)
        }
    }

    /// What it means that `server` of `survey` said who it is but failed to open.
    static func ofServer(_ server: VerifiedServer, _ survey: ServerSurvey, _ error: PlexError) -> Unreached {
        let why: ReachWhy = switch error {
        case .httpStatus(_, _, 401): .refused
        case .transport, .cancelled: .server
        default: .serverError
        }
        return of(why, server.machineIdentifier, survey)
    }

    /// What it means that `server` did not say who it is.
    static func ofUnverified(_ server: UnreachableServer, _ survey: ServerSurvey) -> Unreached {
        of(server.answered ? .serverError : .server, server.machineIdentifier, survey)
    }

    /// `id` cannot be opened, whatever it answered to its name.
    private static func of(_ why: ReachWhy, _ id: String, _ survey: ServerSurvey) -> Unreached {
        let servers = survey.choices.map {
            ServerChoice(machineIdentifier: $0.id, name: $0.name, reachable: $0.reachable && $0.id != id)
        }
        return Unreached(why, server: servers.first { $0.id == id }, servers: servers)
    }
}

/// Signed in, but the server has not answered yet: why, when it is tried again, and the words every
/// Multiplex app uses for both.
public struct Reaching: Sendable, Equatable {
    public enum Next: Sendable, Equatable {
        case trying
        case waiting(until: Date)
    }

    /// The server and the viewer this device remembers.
    public var server: String?
    public var user: String?
    /// Why the last try failed; none has yet without it.
    public var failure: Unreached?
    /// Whether the first try has taken long enough to say so.
    public var slow = false
    public var next = Next.trying

    public init(server: String? = nil, user: String? = nil) {
        self.server = server
        self.user = user
    }

    /// Whether a server can be chosen. An account that has none has nothing to choose.
    public var offersServers: Bool { failure?.why != .noServers }

    /// Whether another of `profiles` can be opened, which takes plex.tv.
    public func offersProfiles(_ profiles: [HomeUser]) -> Bool {
        profiles.count > 1 && failure?.why != .plex && failure?.why != .plexError
    }

    /// Whether there is more to say than that it connects.
    public var hasCard: Bool { failure != nil || slow }

    private var serverName: String { failure?.server?.name ?? server ?? "your Plex server" }

    /// What a screen reader says of the skeleton that stands there meanwhile.
    public var connecting: String { "Connecting to \(serverName)" }

    public var title: String {
        switch failure?.why {
        case nil: "Waiting for \(serverName)"
        case .noServers: "No server to connect to"
        case .plex, .plexError: "Cannot reach plex.tv"
        default: "Cannot reach \(serverName)"
        }
    }

    /// Why, and that the sign-in is still fine.
    public var reason: String {
        "\(why) \(user.map { "You are still signed in as \($0)." } ?? "You are still signed in.")"
    }

    public var why: String { failure?.why.words ?? "It is taking a long time to answer." }

    /// Over a page that shows what it has. One that `lacks` something has no last time to speak of.
    public func notice(lacks: Bool, hasNetwork: Bool = true) -> String {
        "\(hasNetwork ? why : ReachCopy.noNetwork) \(lacks ? ReachCopy.missing : ReachCopy.lastTime)"
    }

    public func status(at now: Date) -> String {
        switch next {
        case let .waiting(until): "Trying again in \(max(0, Int(until.timeIntervalSince(now).rounded(.up)))) s"
        case .trying: failure == nil ? "Still trying" : "Trying again"
        }
    }
}

extension String {
    /// With a space that does not break before the last word, which otherwise can stand on a line alone.
    public var keepingLastWordsTogether: String {
        guard let space = lastIndex(of: " ") else { return self }
        return replacingCharacters(in: space...space, with: "\u{A0}")
    }
}

/// The fixed words around `Reaching`.
public enum ReachCopy {
    public static let tryAgain = "Try Again"
    public static let chooseServer = "Choose Server"
    public static let offlineDownloads = "Open Offline Downloads"
    public static let signOut = "Sign Out"
    /// Over pages that were read before the server went away.
    public static let lastTime = "You are seeing what was here last time."
    public static let missing = "What is missing here comes as soon as it is back."
    public static let noNetwork = "This device has no network."
    public static let chooseDetail = "The next start opens the one you choose, too."
    public static let noServersYet = "plex.tv lists your servers, and it has not answered yet."
    public static let refused = "Plex no longer accepts this device's saved sign-in. Nothing on your server changed. Sign in again to continue."

    public static func answers(_ server: ServerChoice) -> String { "\(server.name) answers." }
    public static func open(_ server: ServerChoice) -> String { "Open \(server.name)" }

    static let all = [tryAgain, chooseServer, offlineDownloads, signOut, lastTime, missing, noNetwork, chooseDetail, noServersYet, refused]
}
