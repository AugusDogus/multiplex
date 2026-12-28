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
    var isTransient: Bool {
        switch self {
        case .transport: true
        case let .httpStatus(_, _, status): status >= 500 || status == 429
        default: false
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
            "That PIN is not correct for \(profile). You are still on your current profile; check the 4-digit PIN and try again."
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

    /// Plain, user-facing message safe for banners and alerts: never exposes raw `plex.direct`
    /// hostnames, IP addresses, or internal tokens.
    public var userFacingMessage: String {
        switch self {
        case let .transport(operation, url, reason):
            "\(operation) could not reach \(Self.friendlyHost(for: url)): \(Self.sanitizeUserMessage(reason)). Check your connection, then retry."
        case let .httpStatus(operation, url, status) where status == 401:
            "\(operation) was rejected by \(Self.friendlyHost(for: url)). It refuses this sign-in. Close and reopen Multiplex to connect again."
        case let .httpStatus(operation, url, status):
            "\(operation) failed on \(Self.friendlyHost(for: url)) (HTTP \(status)). Retry in a moment."
        case let .decoding(operation, url, _):
            "\(operation) received an unexpected response from \(Self.friendlyHost(for: url))."
        case .insecureSchemeRejected:
            "Refused an insecure connection. Enable secure connections on your Plex server."
        default:
            Self.sanitizeUserMessage(description)
        }
    }

    /// What a banner says about this failure, after `context`. `nil` for a cancelled request: the
    /// viewer left the page that wanted it, so nothing went wrong.
    public func notice(after context: String? = nil) -> String? {
        if case .cancelled = self { return nil }
        return [context, userFacingMessage].compactMap { $0 }.joined(separator: " ")
    }

    /// Removes raw `plex.direct` hostnames and IP addresses from any string shown to users.
    public static func sanitizeUserMessage(_ text: String) -> String {
        var output = text
        let patterns: [(String, String)] = [
            (#"https?://[^\s/]*\.plex\.direct(?::\d+)?(?:/[^\s]*)?"#, "your Plex server"),
            (#"\b[a-zA-Z0-9-]+\.[a-zA-Z0-9.-]*plex\.direct(?::\d+)?\b"#, "your Plex server"),
            (#"https?://(?:\d{1,3}\.){3}\d{1,3}(?::\d+)?(?:/[^\s]*)?"#, "your Plex server"),
            (#"\b(?:\d{1,3}\.){3}\d{1,3}(?::\d+)?\b"#, "your Plex server"),
        ]
        for (pattern, replacement) in patterns {
            output = output.replacingOccurrences(of: pattern, with: replacement, options: .regularExpression)
        }
        return output
    }

    private static func friendlyHost(for urlString: String) -> String {
        guard let host = URLComponents(string: urlString)?.host?.lowercased(), !host.isEmpty else {
            return "your Plex server"
        }
        if host.hasSuffix(".plex.direct") || isIPAddress(host) {
            return "your Plex server"
        }
        if host == "plex.tv" || host.hasSuffix(".plex.tv") {
            return "Plex"
        }
        return "your Plex server"
    }

    private static func isIPAddress(_ host: String) -> Bool {
        let parts = host.split(separator: ".")
        if parts.count == 4, parts.allSatisfy({ Int($0) != nil }) { return true }
        return host.contains(":")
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
