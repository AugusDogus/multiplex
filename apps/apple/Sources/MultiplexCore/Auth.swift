import Foundation

/// `plex.tv/api/v2/pins` link session. The short `code` is what users type at plex.tv/link.
public struct Pin: Codable, Sendable, Equatable {
    public let id: Int
    public let code: String
    public let authToken: String?
    public let expiresAt: String?

    public init(id: Int, code: String, authToken: String?, expiresAt: String?) {
        self.id = id
        self.code = code
        self.authToken = authToken
        self.expiresAt = expiresAt
    }

    public enum Status: Sendable, Equatable {
        case pending
        case claimed(token: String)
        case expired
    }

    /// Deterministic lifecycle state at `now`. A claimed token wins over expiry.
    public func status(at now: Date) -> Status {
        if let authToken, !authToken.isEmpty { return .claimed(token: authToken) }
        if let expiry = expiresAt.flatMap(Pin.parseDate), now >= expiry { return .expired }
        return .pending
    }

    static func parseDate(_ value: String) -> Date? {
        let formatter = ISO8601DateFormatter()
        if let date = formatter.date(from: value) { return date }
        formatter.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        return formatter.date(from: value)
    }
}

/// Authenticated `plex.tv` account.
public struct PlexUser: Codable, Sendable, Equatable {
    public let id: Int
    public let uuid: String
    public let username: String
    public let title: String
    public let thumb: String?
}

/// A signed-in account: the token stays next to the identity that obtained it.
public struct PlexSession: Sendable, Equatable {
    public let user: PlexUser
    public let token: String

    public init(user: PlexUser, token: String) {
        self.user = user
        self.token = token
    }
}

/// Client-direct Plex PIN sign-in. No Multiplex service sits in between.
public enum PlexAuth {
    /// `POST /api/v2/pins?strong=false`.
    public static func createPin(_ ctx: PlexContext) async throws(PlexError) -> Pin {
        let op = "Create Plex PIN"
        let url = try PlexURL.make(ctx.endpoints.plexTV, path: "/api/v2/pins", query: ["strong": "false"], operation: op)
        return try await ctx.json(op, .post, url: url, as: Pin.self)
    }

    /// `GET /api/v2/pins/:id`.
    public static func checkPin(_ ctx: PlexContext, id: Int) async throws(PlexError) -> Pin {
        let op = "Check Plex PIN"
        let url = try PlexURL.make(ctx.endpoints.plexTV, path: "/api/v2/pins/\(id)", operation: op)
        return try await ctx.json(op, url: url, as: Pin.self)
    }

    /// Polls until the PIN is linked, expires, or `timeout` passes.
    public static func waitForToken(
        _ ctx: PlexContext,
        pin: Pin,
        interval: Duration = .seconds(2),
        timeout: Duration = .seconds(600),
        clock: ContinuousClock = ContinuousClock()
    ) async throws(PlexError) -> String {
        let deadline = clock.now.advanced(by: timeout)
        while true {
            let current = try await checkPin(ctx, id: pin.id)
            switch current.status(at: Date()) {
            case let .claimed(token):
                return token
            case .expired:
                throw .pinExpired(pinID: pin.id, code: pin.code)
            case .pending where clock.now >= deadline:
                throw .pinExpired(pinID: pin.id, code: pin.code)
            case .pending:
                do {
                    try await clock.sleep(for: interval)
                } catch {
                    throw .cancelled(operation: "Wait for Plex PIN \(pin.code)")
                }
            }
        }
    }

    /// `GET /api/v2/user`.
    public static func signIn(_ ctx: PlexContext, token: String) async throws(PlexError) -> PlexSession {
        let op = "Load Plex account"
        let url = try PlexURL.make(ctx.endpoints.plexTV, path: "/api/v2/user", operation: op)
        let user = try await ctx.json(op, url: url, as: PlexUser.self, token: token)
        return PlexSession(user: user, token: token)
    }
}
