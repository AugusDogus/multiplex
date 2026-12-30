import Foundation

/// One connection candidate tried during discovery and what happened to it.
public struct ConnectionAttempt: Sendable, Equatable {
    public let uri: String
    public let outcome: String
    /// Whether something answered there, only not as it should.
    public let answered: Bool

    public init(uri: String, outcome: String, answered: Bool = false) {
        self.uri = uri
        self.outcome = outcome
        self.answered = answered
    }
}

/// Why a SyncPlay operation failed.
public enum SyncPlayFailure: Sendable, Equatable {
    case connectFailed(room: String, reason: String)
    case timeout(room: String, waitedMs: UInt64)
    case notConnected(room: String)
    case undecodableFrame(reason: String)
    case unsafeEndpoint(room: String, endpoint: String, reason: String)
}

/// Every expected failure in the Multiplex client core. Thrown with typed throws
/// (`throws(PlexError)`) so callers always handle a closed set of cases.
public enum PlexError: Error, Sendable, Equatable, CustomStringConvertible {
    case invalidURL(operation: String, value: String)
    case transport(operation: String, url: String, reason: String)
    case httpStatus(operation: String, url: String, status: Int)
    case decoding(operation: String, url: String, reason: String)
    /// A request body could not be serialized, so nothing was sent.
    case encoding(operation: String, reason: String)
    case cancelled(operation: String)
    case pinExpired(pinID: Int, code: String)
    /// The PIN behind Plex's own sign-in page ran out while the page was open.
    case signInExpired
    case noServerFound
    case serverUnreachable(name: String, machineIdentifier: String, attempts: [ConnectionAttempt])
    case machineIdentifierMismatch(expected: String, actual: String)
    case insecureSchemeRejected(uri: String)
    case itemNotFound(key: String, server: String)
    /// A Watch Together room plays from a different server than the verified one.
    case roomOnOtherServer(room: String, machineIdentifier: String, server: String)
    /// A Watch Together room's media cannot be resolved or loaded from any server this account
    /// reaches, so the room was not joined.
    case roomMediaUnavailable(room: String, reason: String)
    /// A Plex Home PIN was not exactly four digits, so nothing was sent.
    case homePinMalformed
    /// plex.tv rejected the PIN for a protected Plex Home profile.
    case homePinRejected(profile: String)
    /// A Plex key was not a server-relative path, so no authenticated request was made for it.
    case unsafeServerPath(operation: String, key: String)
    case playbackUnsupported(ratingKey: String, title: String, reason: String)
    /// Plex answered a tune with a reason instead of a stream.
    case tuneRefused(channel: String, server: String, reason: String?)
    case syncPlay(SyncPlayFailure)

    /// The same request may succeed later: the connection failed, or the server had a problem.
    public var isTransient: Bool {
        switch self {
        case .transport: true
        case let .httpStatus(_, _, status): status >= 500 || status == 429
        default: false
        }
    }

    /// Whether it is `server` that did not answer, or only with an error of its own.
    public func isSilence(of server: VerifiedServer) -> Bool {
        guard isTransient else { return false }
        switch self {
        case let .transport(_, url, _), let .httpStatus(_, url, _): return URL(string: url).map { PlexURL.sameOrigin($0, server.uri) } ?? false
        default: return false
        }
    }

    public var description: String {
        switch self {
        case let .invalidURL(operation, value):
            "\(operation) failed: '\(value)' is not a valid URL. Nothing was sent; check the server or endpoint configuration."
        case let .transport(operation, url, reason):
            "\(operation) could not reach \(redacted(url)): \(reason). Check your network connection, then retry."
        case let .httpStatus(operation, url, status) where status == 401:
            "\(operation) was rejected by \(redacted(url)) (HTTP 401). It refuses this sign-in; close and reopen Multiplex to connect again."
        case let .httpStatus(operation, url, status):
            "\(operation) failed at \(redacted(url)) with HTTP \(status). Nothing was changed locally; retry, and check the server is online if it persists."
        case let .decoding(operation, url, reason):
            "\(operation) got a response from \(redacted(url)) that Multiplex could not read (\(reason)). The server may be running an incompatible version."
        case let .encoding(operation, reason):
            "\(operation) could not build its request (\(reason)). Nothing was sent and your Plex settings are unchanged; retry, and report this if it persists."
        case let .cancelled(operation):
            "\(operation) was cancelled before it finished. Nothing was saved."
        case let .pinExpired(_, code):
            "PIN \(code) was not linked before it expired. Nothing was saved; request a new PIN and enter it at plex.tv/link."
        case .signInExpired:
            "Plex sign-in expired before it was completed. Nothing was saved; try signing in again."
        case .noServerFound:
            "This Plex account has no media servers. Add or share a server at plex.tv, then sign in again."
        case let .serverUnreachable(name, _, attempts):
            "Could not verify \"\(name)\" on any of \(attempts.count) advertised connections. Your account and libraries are unchanged; check the server is online, then retry."
        case let .machineIdentifierMismatch(expected, actual):
            "Server identity mismatch: expected machine \(expected), got \(actual). Multiplex refused the connection to avoid talking to the wrong server."
        case let .insecureSchemeRejected(uri):
            "Refused plain HTTP connection \(redacted(uri)). Multiplex never downgrades HTTPS; enable secure connections on the server."
        case let .unsafeServerPath(operation, key):
            "\(operation) was refused: '\(key)' is not a path on the verified server, so no token was sent. Pick another item; if this keeps happening, the server returned unexpected metadata."
        case let .roomOnOtherServer(room, machineIdentifier, server):
            "Room \(room) plays from server \(machineIdentifier), not \(server). You stayed out of the room; ask the host which server it is on."
        case let .roomMediaUnavailable(room, reason):
            "Can't join \"\(room)\": \(reason). You stayed out of the room and nothing started playing; ask the host to share that server with you, or start a room for something else."
        case .homePinMalformed:
            "Plex Home PINs are exactly 4 digits. Nothing was sent; enter the profile's 4-digit PIN."
        case let .homePinRejected(profile):
            "Plex did not accept that PIN for \(profile). You are still signed in as before. Check the PIN, then try again."
        case let .itemNotFound(key, server):
            "\(server) has no item at \(key). It may have been removed; pick something else to watch."
        case let .tuneRefused(channel, server, reason):
            "\(channel) could not be tuned. \(server) said: \(reason ?? "nothing about why.") Check the DVR in Plex settings, then try again."
        case let .playbackUnsupported(_, title, reason):
            "Cannot play \"\(title)\": \(reason). Ask the server owner to enable transcoding, or try another device."
        case let .syncPlay(failure):
            switch failure {
            case let .connectFailed(room, reason):
                "SyncPlay closed before joining room \(room) (\(reason)). Join the room over Watch Together first, then retry."
            case let .timeout(room, waitedMs):
                "SyncPlay did not answer for room \(room) within \(waitedMs)ms. Check the SyncPlay endpoint is reachable, then retry."
            case let .notConnected(room):
                "Not connected to room \(room); the action was not sent. Reconnect, then retry."
            case let .undecodableFrame(reason):
                "Received a SyncPlay frame Multiplex could not read (\(reason)). Playback state was not changed."
            case let .unsafeEndpoint(room, endpoint, reason):
                "Room \(room) advertised SyncPlay at \(endpoint), which \(reason). Nothing was sent; ask the host to recreate the room."
            }
        }
    }

    /// What a viewer reads: what went wrong and what to do, in the same words as every Multiplex
    /// app. Addresses, status codes and other causes are only in `description`.
    public var userFacingMessage: String {
        switch self {
        case let .transport(_, url, _):
            "\(Self.asked(url)) could not be reached. Check your connection, then try again."
        case let .httpStatus(_, url, status):
            switch status {
            // Plex forgets a room once it ends, and says the same to whoever was not invited.
            case 403 ... 404 where URLComponents(string: url)?.path.hasPrefix("/rooms/") == true:
                "This Watch Together room has ended, or you are not invited to it. Ask the host for a new link."
            case 401: "\(Self.asked(url)) refuses this sign-in. Close and reopen Multiplex to connect again."
            case 403: "\(Self.asked(url)) does not allow this account to do that. The server's owner can change what it may do."
            case 404: "\(Self.asked(url)) no longer has this. It may have been moved or removed."
            case 429: "\(Self.asked(url)) is busy. Wait a minute, then try again."
            default: "\(Self.asked(url)) ran into a problem. Try again in a moment."
            }
        case let .decoding(_, url, _):
            "\(Self.asked(url)) sent an answer Multiplex could not read. Try again in a moment. If it keeps happening, Multiplex or the server may need an update."
        case .encoding:
            "Multiplex could not put this together, so nothing was sent. Check what you entered, then try again."
        case .invalidURL:
            "Your Plex server gave an address that does not work. Sign out and in again to refresh it."
        case .cancelled:
            "This was stopped before it finished."
        case let .pinExpired(_, code):
            "The code \(code) ran out before it was entered. Nothing was saved. Get a new code and enter it at plex.tv/link."
        case .signInExpired:
            "The Plex sign-in ran out before it was finished. Nothing was saved. Try signing in again."
        case .noServerFound:
            "This Plex account has no server yet. Add or share one at plex.tv, then sign in again."
        case let .serverUnreachable(name, _, _):
            "\(name) does not answer. Your account and libraries are unchanged. Check that the server is on, then try again."
        case .machineIdentifierMismatch:
            "Another server answered in place of yours, so Multiplex did not connect to it. Sign out and in again to look for yours."
        case .insecureSchemeRejected:
            "Multiplex refused an insecure connection. Turn on secure connections on your Plex server."
        case .unsafeServerPath:
            "Your Plex server pointed somewhere else for this, so Multiplex did not follow it. Pick something else."
        case .roomOnOtherServer:
            "This room plays from another Plex server. You stayed out of the room. Ask the host to share that server with you."
        case let .roomMediaUnavailable(room, reason):
            "\"\(room)\" could not be joined: \(reason). You stayed out of the room. Ask the host to share that server with you, or start a room for something else."
        case .homePinMalformed:
            "A Plex Home PIN has exactly 4 digits. Enter the 4-digit PIN of the profile."
        case let .homePinRejected(profile):
            "Plex did not accept that PIN for \(profile). You are still signed in as before. Check the PIN, then try again."
        case let .itemNotFound(_, server):
            "\(server) no longer has this. It may have been moved or removed. Pick something else to watch."
        case let .tuneRefused(channel, server, reason):
            "\(channel) could not be opened. \(server) said: \(reason ?? "nothing about why.") Check the DVR in Plex settings, then try again."
        case let .playbackUnsupported(_, title, reason):
            "\"\(title)\" cannot be played: \(reason). Pick something else, or ask the server's owner to check it."
        case let .syncPlay(failure):
            switch failure {
            case .connectFailed:
                "The Watch Together room could not be joined. It may have ended. Your video is still here. Try again, or ask the host for a new room."
            case .timeout:
                "The Watch Together room did not answer in time. Your video is still here. Check your connection, then join the room again."
            case .notConnected:
                "You are not connected to the room right now, so the others did not see that. Reconnect from the room, then try again."
            case .undecodableFrame:
                "The room sent something Multiplex did not understand. Your video goes on. If you drift apart, leave the room and join it again."
            case .unsafeEndpoint:
                "This room asks to connect somewhere that is not Plex, so Multiplex stayed out of it. Ask the host to make a new room."
            }
        }
    }

    /// What a banner says about this failure, after `context`. `nil` for a cancelled request: the
    /// viewer left the page that wanted it, so nothing went wrong.
    public func notice(after context: String? = nil) -> Problem? {
        if case .cancelled = self { return nil }
        return Problem(self, after: context)
    }

    /// Who answers at `url`, as a viewer knows them.
    private static func asked(_ url: String) -> String {
        let host = URLComponents(string: url)?.host?.lowercased() ?? ""
        return host == "plex.tv" || host.hasSuffix(".plex.tv") ? "Plex" : "Your Plex server"
    }
}

/// Strips `X-Plex-Token` values so errors are safe to log and display.
func redacted(_ url: String) -> String {
    guard var components = URLComponents(string: url), let items = components.queryItems else { return url }
    components.queryItems = items.map { item in
        item.name == "X-Plex-Token" ? URLQueryItem(name: item.name, value: "redacted") : item
    }
    return components.string ?? url
}
