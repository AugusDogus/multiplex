import Foundation

/// `/api/v2/pins` link session. The short `code` is what users type at plex.tv/link; a strong
/// PIN's is long, and only Plex's own sign-in page takes it.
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
    public let email: String?
    public let subscription: PlexSubscription?
    /// What Plex calls the plan, such as `Lifetime Plex Pass`.
    public let subscriptionDescription: String?

    public init(
        id: Int,
        uuid: String,
        username: String,
        title: String,
        thumb: String?,
        email: String? = nil,
        subscription: PlexSubscription? = nil,
        subscriptionDescription: String? = nil
    ) {
        self.id = id
        self.uuid = uuid
        self.username = username
        self.title = title
        self.thumb = thumb
        self.email = email
        self.subscription = subscription
        self.subscriptionDescription = subscriptionDescription
    }

    public var hasPlexPass: Bool { subscription?.active ?? false }

    /// The Plex Pass line on the account drawer: the plan's name, or an offer without one.
    public var plexPassLabel: String {
        guard hasPlexPass else { return "Upgrade to Plex Pass" }
        guard let subscriptionDescription, !subscriptionDescription.isEmpty else { return "Plex Pass" }
        return subscriptionDescription
    }
}

/// Plex Pass state on the account.
public struct PlexSubscription: Codable, Sendable, Equatable {
    public let active: Bool

    public init(active: Bool) { self.active = active }

    public init(from decoder: Decoder) throws {
        active = try decoder.container(keyedBy: CodingKeys.self).decodeFlexibleBool(forKey: .active)
    }
}

/// Plex's own account pages, opened in the browser.
public enum PlexAccountPage {
    public static let terms = builtIn("https://www.plex.tv/about/privacy-legal/plex-terms-of-service/")
    public static let privacy = builtIn("https://www.plex.tv/about/privacy-legal/")
    public static let account = builtIn("https://app.plex.tv/desktop/#!/settings/account")
    public static let billing = builtIn("https://clients.plex.tv/users/payments")

    public static func plexPass(for user: PlexUser) -> URL {
        user.hasPlexPass ? builtIn("https://clients.plex.tv/subscription") : builtIn("https://www.plex.tv/plans/")
    }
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

    /// `POST /api/v2/pins?strong=true`, for `signInPage`. Made at `clients.plex.tv`, where the page
    /// looks it up: plex.tv has no IPv6 address, so a PIN made there can seem to come from another
    /// device, and the page then warns of an attack.
    public static func createStrongPin(_ ctx: PlexContext) async throws(PlexError) -> Pin {
        let op = "Create Plex PIN"
        let url = try PlexURL.make(PlexSidebarPins.clientsOrigin(ctx.endpoints), path: "/api/v2/pins", query: ["strong": "true"], operation: op)
        return try await ctx.json(op, .post, url: url, as: Pin.self)
    }

    /// The strong PIN as it is now. Plex wants its code along with its id.
    public static func checkStrongPin(_ ctx: PlexContext, _ pin: Pin) async throws(PlexError) -> Pin {
        let op = "Check Plex PIN"
        let url = try PlexURL.make(PlexSidebarPins.clientsOrigin(ctx.endpoints), path: "/api/v2/pins/\(pin.id)", query: ["code": pin.code], operation: op)
        return try await ctx.json(op, url: url, as: Pin.self)
    }

    /// Plex's own sign-in page for a strong PIN, or `nil` where there is none. It carries no
    /// `forwardUrl`: besides web addresses the page takes only the schemes of a few apps it knows,
    /// and with any other, such as `multiplex://`, it does not start at all.
    public static func signInPage(_ ctx: PlexContext, _ pin: Pin) -> URL? {
        guard let page = ctx.endpoints.signInPage else { return nil }
        var components = URLComponents(url: page, resolvingAgainstBaseURL: true)
        let items = [
            ("clientID", ctx.identity.clientIdentifier),
            ("code", pin.code),
            ("context[device][product]", ctx.identity.product),
        ]
        components?.percentEncodedFragment = "?" + items.map { "\(PlexURL.encode($0))=\(PlexURL.encode($1))" }.joined(separator: "&")
        return components?.url
    }

    /// `GET /api/v2/pins/:id`.
    public static func checkPin(_ ctx: PlexContext, id: Int) async throws(PlexError) -> Pin {
        let op = "Check Plex PIN"
        let url = try PlexURL.make(ctx.endpoints.plexTV, path: "/api/v2/pins/\(id)", operation: op)
        return try await ctx.json(op, url: url, as: Pin.self)
    }

    /// Polls until the PIN is linked, expires, or `timeout` passes. One failed check must not cost
    /// the viewer their code: approving it in Safari suspends the app with a request in flight.
    public static func waitForToken(
        _ ctx: PlexContext,
        pin: Pin,
        interval: Duration = .seconds(2),
        timeout: Duration = .seconds(600),
        clock: ContinuousClock = ContinuousClock()
    ) async throws(PlexError) -> String {
        let deadline = clock.now.advanced(by: timeout)
        while true {
            do throws(PlexError) {
                switch try await checkPin(ctx, id: pin.id).status(at: Date()) {
                case let .claimed(token):
                    return token
                case .expired:
                    throw .pinExpired(pinID: pin.id, code: pin.code)
                case .pending where clock.now >= deadline:
                    throw .pinExpired(pinID: pin.id, code: pin.code)
                case .pending:
                    break
                }
            } catch where error.isTransient && clock.now < deadline {
                // Check again after the usual wait.
            }
            do {
                try await clock.sleep(for: interval)
            } catch {
                throw .cancelled(operation: "Wait for Plex PIN \(pin.code)")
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
