import Foundation

/// Where a client talks to. Live and Emulator share every code path; only base URLs and
/// the plain-HTTP policy differ. Plain HTTP to a media server is only ever allowed against
/// the loopback emulator, never silently against live Plex.
public struct Endpoints: Sendable, Equatable {
    public enum Kind: Sendable, Equatable {
        case live
        case emulator(origin: URL)
    }

    public let kind: Kind
    public let plexTV: URL
    public let together: URL
    public let syncPlay: URL
    /// Where the user types the PIN code.
    public let link: URL
    /// Plex Discover metadata provider (account Watchlist).
    public let discover: URL
    /// Plex Community GraphQL endpoint (friends directory).
    public let community: URL

    public static let live = Endpoints(
        kind: .live,
        plexTV: builtIn("https://plex.tv"),
        together: builtIn("https://together.plex.tv"),
        syncPlay: builtIn("wss://syncplay.plex.tv/ws"),
        link: builtIn("https://plex.tv/link"),
        discover: builtIn("https://discover.provider.plex.tv"),
        community: builtIn("https://community.plex.tv/api")
    )

    /// One local `@multiplex/emulate` origin serves plex.tv, PMS, Watch Together and SyncPlay.
    public static func emulator(origin: URL) throws(PlexError) -> Endpoints {
        guard var socket = URLComponents(url: origin, resolvingAgainstBaseURL: false),
              let scheme = socket.scheme, socket.host != nil
        else { throw .invalidURL(operation: "Configure emulator endpoints", value: origin.absoluteString) }
        socket.scheme = scheme == "https" ? "wss" : "ws"
        socket.path = "/ws"
        socket.query = nil
        guard let syncPlay = socket.url,
              let link = URL(string: "/link", relativeTo: origin)?.absoluteURL,
              let community = URL(string: "/community/api", relativeTo: origin)?.absoluteURL
        else {
            throw .invalidURL(operation: "Configure emulator endpoints", value: origin.absoluteString)
        }
        return Endpoints(
            kind: .emulator(origin: origin),
            plexTV: origin,
            together: origin,
            syncPlay: syncPlay,
            link: link,
            discover: origin,
            community: community
        )
    }

    public var isEmulator: Bool {
        if case .emulator = kind { return true }
        return false
    }

    /// Plex's own sign-in page. The emulator has none: its PIN is approved by code.
    public var signInPage: URL? { isEmulator ? nil : builtIn("https://app.plex.tv/auth") }

    public var allowsPlainHTTPServers: Bool { isEmulator }

    public var connectionPolicy: ConnectionPolicy {
        allowsPlainHTTPServers ? .allowExplicitLANHTTP : .httpsOnly
    }

    /// Which environment a saved credential belongs to: `live`, or `emulator:<origin>` for one
    /// canonical emulator origin. Tokens are stored per scope so switching environments never
    /// sends a live Plex token to the emulator (or the reverse).
    public var credentialScope: String {
        switch kind {
        case .live:
            return "live"
        case let .emulator(origin):
            guard let components = URLComponents(url: origin, resolvingAgainstBaseURL: true),
                  let scheme = components.scheme?.lowercased(), let host = components.host?.lowercased()
            else { return "emulator:\(origin.absoluteString)" }
            let port = components.port ?? (scheme == "https" ? 443 : 80)
            return "emulator:\(scheme)://\(host):\(port)"
        }
    }
}

/// Builds a compile-time constant URL. Only for string literals owned by this module.
func builtIn(_ literal: StaticString) -> URL {
    guard let url = URL(string: "\(literal)") else {
        preconditionFailure("Built-in URL literal '\(literal)' is invalid")
    }
    return url
}

/// Stable client identity sent in `X-Plex-*` headers.
public struct ClientIdentity: Sendable, Equatable, Codable {
    public let clientIdentifier: String
    public let product: String
    public let version: String
    public let platform: String
    public let device: String

    public init(clientIdentifier: String, platform: String, device: String, product: String = "Multiplex", version: String = "2.0.0") {
        self.clientIdentifier = clientIdentifier
        self.product = product
        self.version = version
        self.platform = platform
        self.device = device
    }

    public var headers: [String: String] {
        [
            "X-Plex-Client-Identifier": clientIdentifier,
            "X-Plex-Product": product,
            "X-Plex-Version": version,
            "X-Plex-Platform": platform,
            "X-Plex-Device": device,
            "X-Plex-Device-Name": "\(product) \(device)",
        ]
    }
}

/// Everything a client call needs: who we are, where we talk to, and how bytes move.
public struct PlexContext: Sendable {
    public let endpoints: Endpoints
    public let identity: ClientIdentity
    public let transport: any HTTPTransport

    public init(endpoints: Endpoints, identity: ClientIdentity, transport: any HTTPTransport = URLSessionHTTPTransport()) {
        self.endpoints = endpoints
        self.identity = identity
        self.transport = transport
    }

    func send(
        _ operation: String,
        _ method: HTTPMethod = .get,
        url: URL,
        token: String? = nil,
        body: Data? = nil,
        accept: String = "application/json",
        timeout: Duration = .seconds(15),
        headers overrides: [String: String] = [:]
    ) async throws(PlexError) -> HTTPResponse {
        var headers = identity.headers
        headers["Accept"] = accept
        if let token { headers["X-Plex-Token"] = token }
        if body != nil { headers["Content-Type"] = "application/json" }
        headers.merge(overrides) { _, override in override }
        let response = try await transport.send(
            HTTPRequest(method: method, url: url, headers: headers, body: body, timeout: timeout),
            operation: operation
        )
        guard (200..<300).contains(response.status) else {
            throw .httpStatus(operation: operation, url: url.absoluteString, status: response.status)
        }
        return response
    }

    func json<T: Decodable>(
        _ operation: String,
        _ method: HTTPMethod = .get,
        url: URL,
        as type: T.Type,
        token: String? = nil,
        body: Data? = nil,
        timeout: Duration = .seconds(15),
        headers: [String: String] = [:]
    ) async throws(PlexError) -> T {
        let response = try await send(operation, method, url: url, token: token, body: body, timeout: timeout, headers: headers)
        do {
            return try JSONDecoder().decode(T.self, from: response.body)
        } catch {
            throw .decoding(operation: operation, url: url.absoluteString, reason: String(describing: error))
        }
    }
}

/// Deterministic URL construction with strict query encoding (`&`, `=`, `+` and `/` are escaped)
/// and RFC 3986 path segment encoding (preserving literal colons `:` such as Plex EPG providers).
public enum PlexURL {
    private static let queryValueAllowed: CharacterSet = {
        var set = CharacterSet.alphanumerics
        set.insert(charactersIn: "-._~")
        return set
    }()

    /// RFC 3986 `pchar` (unreserved + sub-delims + `:` + `@`) so Plex path segments such as
    /// `tv.plex.providers.epg.xmltv:73` keep literal colons without turning into `%3A`.
    private static let pathSegmentAllowed: CharacterSet = {
        var set = CharacterSet.alphanumerics
        set.insert(charactersIn: "-._~!$&'()*+,;=:@")
        return set
    }()

    public static func make(
        _ base: URL,
        path: String,
        query: KeyValuePairs<String, String> = [:],
        operation: String
    ) throws(PlexError) -> URL {
        try make(base, path: path, items: query.map { ($0.key, $0.value) }, operation: operation)
    }

    public static func make(
        _ base: URL,
        path: String,
        items: [(String, String)],
        operation: String
    ) throws(PlexError) -> URL {
        guard var components = URLComponents(url: base, resolvingAgainstBaseURL: true) else {
            throw .invalidURL(operation: operation, value: base.absoluteString)
        }
        let normalizedPath = path.hasPrefix("/") ? path : "/" + path
        components.percentEncodedPath = normalizePercentEncodedPath(normalizedPath)
        let encoded = items.map { name, value in "\(encode(name))=\(encode(value))" }
        components.percentEncodedQuery = encoded.isEmpty ? nil : encoded.joined(separator: "&")
        guard let url = components.url else {
            throw .invalidURL(operation: operation, value: "\(base.absoluteString)\(path)")
        }
        return url
    }

    /// Builds an authenticated URL for an untrusted, server-relative Plex key (metadata, part or
    /// room source keys). Absolute URLs, `//host` references and backslashes are refused; a
    /// query-bearing key is split into its path and query items rather than stuffed into the
    /// path; and the result must stay on `base`'s origin.
    public static func server(
        _ base: URL,
        key: String,
        items: [(String, String)] = [],
        operation: String
    ) throws(PlexError) -> URL {
        guard key.hasPrefix("/"), !key.hasPrefix("//"), !key.contains("\\"),
              let parsed = URLComponents(string: key), parsed.scheme == nil, parsed.host == nil,
              var components = URLComponents(url: base, resolvingAgainstBaseURL: true)
        else { throw .unsafeServerPath(operation: operation, key: key) }
        components.percentEncodedPath = normalizePercentEncodedPath(parsed.percentEncodedPath)
        let encoded = items.map { name, value in "\(encode(name))=\(encode(value))" }
        let query = ([parsed.percentEncodedQuery].compactMap { $0 }.filter { !$0.isEmpty }) + encoded
        components.percentEncodedQuery = query.isEmpty ? nil : query.joined(separator: "&")
        components.fragment = nil
        guard let url = components.url else { throw .invalidURL(operation: operation, value: "\(base.absoluteString)\(key)") }
        guard sameOrigin(url, base) else { throw .unsafeServerPath(operation: operation, key: key) }
        return url
    }

    static func sameOrigin(_ a: URL, _ b: URL) -> Bool {
        func origin(_ url: URL) -> (String?, String?, Int?) {
            let c = URLComponents(url: url, resolvingAgainstBaseURL: true)
            let scheme = c?.scheme?.lowercased()
            return (scheme, c?.host?.lowercased(), c?.port ?? (scheme == "https" ? 443 : scheme == "http" ? 80 : nil))
        }
        return origin(a) == origin(b)
    }

    static func encode(_ value: String) -> String {
        value.addingPercentEncoding(withAllowedCharacters: queryValueAllowed) ?? value
    }

    /// Encodes a single URL path segment while preserving RFC 3986 `pchar` characters (including `:`).
    public static func encodePathSegment(_ value: String) -> String {
        value.addingPercentEncoding(withAllowedCharacters: pathSegmentAllowed) ?? value
    }

    /// Preserves literal colons (`:`) in path segments while leaving valid percent escapes intact
    /// and percent-encoding any stray unsafe characters (like spaces).
    private static func normalizePercentEncodedPath(_ path: String) -> String {
        let withLiteralColons = path
            .replacingOccurrences(of: "%3A", with: ":")
            .replacingOccurrences(of: "%3a", with: ":")
        var allowed = pathSegmentAllowed
        allowed.insert(charactersIn: "/%")
        return withLiteralColons.addingPercentEncoding(withAllowedCharacters: allowed) ?? withLiteralColons
    }
}
