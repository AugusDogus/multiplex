import Foundation

/// Whether insecure HTTP LAN candidates may be used. Defaults to strict HTTPS-only so the
/// client never silently downgrades HTTPS to HTTP.
public enum ConnectionPolicy: Sendable, Equatable {
    case httpsOnly
    case allowExplicitLANHTTP
}

/// Candidate connection advertised by `plex.tv/api/v2/resources` (`*.plex.direct` or LAN).
public struct ServerConnection: Codable, Sendable, Equatable {
    public let scheme: String
    public let address: String
    public let port: Int
    public let uri: String
    public let local: Bool
    public let relay: Bool
    public let ipv6: Bool?

    enum CodingKeys: String, CodingKey {
        case scheme = "protocol"
        case address, port, uri, local, relay
        case ipv6 = "IPv6"
    }

    public init(scheme: String, address: String, port: Int, uri: String, local: Bool, relay: Bool, ipv6: Bool? = nil) {
        self.scheme = scheme
        self.address = address
        self.port = port
        self.uri = uri
        self.local = local
        self.relay = relay
        self.ipv6 = ipv6
    }

    /// The scheme the URI really parses to; the advertised `protocol` field is not trusted.
    var parsedScheme: String? {
        guard let components = URLComponents(string: uri), components.host != nil else { return nil }
        return components.scheme?.lowercased()
    }

    public var isHTTPS: Bool { parsedScheme == "https" }

    var isExplicitLANHTTP: Bool { parsedScheme == "http" && local && !relay }

    /// 0 local HTTPS, 1 remote HTTPS, 2 relay HTTPS, 3 opt-in LAN HTTP, 4 anything else.
    var priority: Int {
        switch (isHTTPS, local, relay) {
        case (true, true, false): 0
        case (true, false, false): 1
        case (true, _, true): 2
        case (false, true, false): 3
        case (false, _, _): 4
        }
    }
}

public struct ServerResource: Codable, Sendable, Equatable {
    public let name: String
    public let product: String
    public let provides: String
    public let clientIdentifier: String
    public let accessToken: String?
    public let httpsRequired: Bool?
    public let owned: Bool?
    public let connections: [ServerConnection]

    public init(
        name: String,
        product: String = "Plex Media Server",
        provides: String = "server",
        clientIdentifier: String,
        accessToken: String? = nil,
        httpsRequired: Bool? = nil,
        owned: Bool? = nil,
        connections: [ServerConnection]
    ) {
        self.name = name
        self.product = product
        self.provides = provides
        self.clientIdentifier = clientIdentifier
        self.accessToken = accessToken
        self.httpsRequired = httpsRequired
        self.owned = owned
        self.connections = connections
    }

    public var isMediaServer: Bool { provides.split(separator: ",").contains("server") }
}

/// A Plex Media Server whose `/identity` answered with the machine ID plex.tv advertised.
public struct VerifiedServer: Sendable, Equatable, Identifiable {
    public let name: String
    public let machineIdentifier: String
    public let uri: URL
    public let accessToken: String
    public let local: Bool
    public let relay: Bool
    public let owned: Bool

    public var id: String { machineIdentifier }

    public init(
        name: String,
        machineIdentifier: String,
        uri: URL,
        accessToken: String,
        local: Bool,
        relay: Bool,
        owned: Bool = false
    ) {
        self.name = name
        self.machineIdentifier = machineIdentifier
        self.uri = uri
        self.accessToken = accessToken
        self.local = local
        self.relay = relay
        self.owned = owned
    }
}

public enum Candidate: Sendable, Equatable {
    case attempt(ServerConnection)
    case refused(uri: String, reason: String)
}

public enum Discovery {
    /// Orders candidates HTTPS-first (local, remote, relay), IPv4 before IPv6, then by URI.
    /// HTTP is refused unless the policy opts into explicit LAN HTTP and the server allows it.
    /// HTTPS URIs are never rewritten to HTTP.
    public static func candidates(for resource: ServerResource, policy: ConnectionPolicy) -> [Candidate] {
        resource.connections
            .sorted { a, b in
                if a.priority != b.priority { return a.priority < b.priority }
                if (a.ipv6 ?? false) != (b.ipv6 ?? false) { return b.ipv6 ?? false }
                return a.uri.utf8.lexicographicallyPrecedes(b.uri.utf8)
            }
            .map { connection -> Candidate in
                if connection.isHTTPS { return .attempt(connection) }
                switch policy {
                case .httpsOnly:
                    return .refused(uri: connection.uri, reason: "refused: plain HTTP is only allowed against the local emulator")
                case .allowExplicitLANHTTP where resource.httpsRequired == true:
                    return .refused(uri: connection.uri, reason: "refused: server requires HTTPS")
                case .allowExplicitLANHTTP where !connection.isExplicitLANHTTP:
                    return .refused(uri: connection.uri, reason: "refused: plain HTTP is only allowed on a direct LAN connection")
                case .allowExplicitLANHTTP:
                    return .attempt(connection)
                }
            }
    }

    /// Accepts a probed endpoint only when it proves to be the advertised machine over an
    /// allowed scheme.
    public static func verify(
        resource: ServerResource,
        connection: ServerConnection,
        observedMachineIdentifier: String,
        policy: ConnectionPolicy,
        fallbackToken: String
    ) throws(PlexError) -> VerifiedServer {
        guard observedMachineIdentifier == resource.clientIdentifier else {
            throw .machineIdentifierMismatch(expected: resource.clientIdentifier, actual: observedMachineIdentifier)
        }
        if !connection.isHTTPS {
            guard policy == .allowExplicitLANHTTP, connection.isExplicitLANHTTP else {
                throw .insecureSchemeRejected(uri: connection.uri)
            }
        }
        guard let uri = URL(string: connection.uri) else {
            throw .invalidURL(operation: "Verify Plex Media Server identity", value: connection.uri)
        }
        return VerifiedServer(
            name: resource.name,
            machineIdentifier: resource.clientIdentifier,
            uri: uri,
            accessToken: resource.accessToken ?? fallbackToken,
            local: connection.local,
            relay: connection.relay,
            owned: resource.owned ?? false
        )
    }

    /// `GET /api/v2/resources?includeHttps=1&includeRelay=1`, keeping only media servers.
    public static func resources(_ ctx: PlexContext, token: String) async throws(PlexError) -> [ServerResource] {
        let op = "List Plex resources"
        let url = try PlexURL.make(
            ctx.endpoints.plexTV,
            path: "/api/v2/resources",
            query: ["includeHttps": "1", "includeRelay": "1"],
            operation: op
        )
        return try await ctx.json(op, url: url, as: [ServerResource].self, token: token).filter(\.isMediaServer)
    }

    private struct Identity: Decodable {
        struct Container: Decodable { let machineIdentifier: String }
        let MediaContainer: Container
    }

    /// Probes every eligible candidate concurrently and picks the highest-priority verified endpoint.
    public static func connect(_ ctx: PlexContext, resource: ServerResource, token: String) async throws(PlexError) -> VerifiedServer {
        let policy = ctx.endpoints.connectionPolicy
        let ordered = candidates(for: resource, policy: policy)

        enum CandidateOutcome: Sendable {
            case verified(VerifiedServer)
            case attempt(ConnectionAttempt)
            case cancelled(String)
        }

        let results = await withTaskGroup(of: (Int, CandidateOutcome).self) { group in
            for (index, candidate) in ordered.enumerated() {
                group.addTask {
                    switch candidate {
                    case let .refused(uri, reason):
                        return (index, .attempt(ConnectionAttempt(uri: uri, outcome: reason)))
                    case let .attempt(connection):
                        do throws(PlexError) {
                            guard let base = URL(string: connection.uri) else {
                                throw PlexError.invalidURL(operation: "Verify Plex Media Server identity", value: connection.uri)
                            }
                            let op = "Verify Plex Media Server identity"
                            // Unauthenticated: no token goes anywhere until the machine ID is verified.
                            let url = try PlexURL.make(base, path: "/identity", operation: op)
                            let identity = try await ctx.json(op, url: url, as: Identity.self, timeout: .seconds(4))
                            let verified = try verify(
                                resource: resource,
                                connection: connection,
                                observedMachineIdentifier: identity.MediaContainer.machineIdentifier,
                                policy: policy,
                                fallbackToken: token
                            )
                            return (index, .verified(verified))
                        } catch .cancelled(let operation) {
                            return (index, .cancelled(operation))
                        } catch let .machineIdentifierMismatch(expected, actual) {
                            return (index, .attempt(ConnectionAttempt(uri: connection.uri, outcome: "machine ID mismatch: expected \(expected), got \(actual)")))
                        } catch {
                            return (index, .attempt(ConnectionAttempt(uri: connection.uri, outcome: "unreachable: \(error.description)")))
                        }
                    }
                }
            }
            var collected: [(Int, CandidateOutcome)] = []
            for await entry in group { collected.append(entry) }
            return collected.sorted { $0.0 < $1.0 }.map(\.1)
        }

        var attempts: [ConnectionAttempt] = []
        for outcome in results {
            switch outcome {
            case let .verified(server):
                return server
            case let .attempt(attempt):
                attempts.append(attempt)
            case let .cancelled(op):
                throw .cancelled(operation: op)
            }
        }
        throw .serverUnreachable(name: resource.name, machineIdentifier: resource.clientIdentifier, attempts: attempts)
    }

    /// Discovers and verifies every reachable media server on the account, owned servers first.
    public static func allServers(_ ctx: PlexContext, token: String) async throws(PlexError) -> [VerifiedServer] {
        let servers = try await resources(ctx, token: token)
        guard !servers.isEmpty else { throw .noServerFound }
        // Stable partition: owned servers first, preserving plex.tv order within each group.
        let ordered = servers.filter { $0.owned == true } + servers.filter { $0.owned != true }

        enum ProbeOutcome: Sendable {
            case verified(VerifiedServer)
            case unreachable(name: String, machineIdentifier: String, attempts: [ConnectionAttempt])
            case failed(PlexError)
        }

        let results = await withTaskGroup(of: (Int, ProbeOutcome).self) { group in
            for (offset, resource) in ordered.enumerated() {
                group.addTask {
                    do throws(PlexError) {
                        let server = try await connect(ctx, resource: resource, token: token)
                        return (offset, .verified(server))
                    } catch let .serverUnreachable(name, machineIdentifier, attempts) {
                        return (offset, .unreachable(name: name, machineIdentifier: machineIdentifier, attempts: attempts))
                    } catch {
                        return (offset, .failed(error))
                    }
                }
            }
            var collected: [(Int, ProbeOutcome)] = []
            for await entry in group { collected.append(entry) }
            return collected.sorted { $0.0 < $1.0 }.map(\.1)
        }

        var verified: [VerifiedServer] = []
        var failures: [(name: String, machineIdentifier: String, attempts: [ConnectionAttempt])] = []
        for result in results {
            switch result {
            case let .verified(server):
                verified.append(server)
            case let .unreachable(name, machineIdentifier, attempts):
                failures.append((name, machineIdentifier, attempts))
            case let .failed(error):
                if case .cancelled = error { throw error }
            }
        }
        if !verified.isEmpty { return verified }
        guard let first = failures.first else { throw .noServerFound }
        if failures.count == 1 {
            throw .serverUnreachable(name: first.name, machineIdentifier: first.machineIdentifier, attempts: first.attempts)
        }
        throw .serverUnreachable(
            name: failures.map(\.name).joined(separator: ", "),
            machineIdentifier: first.machineIdentifier,
            attempts: failures.flatMap(\.attempts)
        )
    }

    /// Discovers and verifies the first media server on the account, trying each in order.
    public static func firstServer(_ ctx: PlexContext, token: String) async throws(PlexError) -> VerifiedServer {
        let servers = try await resources(ctx, token: token)
        let ordered = servers.filter { $0.owned == true } + servers.filter { $0.owned != true }
        var failures: [(name: String, machineIdentifier: String, attempts: [ConnectionAttempt])] = []
        for resource in ordered {
            do throws(PlexError) {
                return try await connect(ctx, resource: resource, token: token)
            } catch let .serverUnreachable(name, machineIdentifier, attempts) {
                failures.append((name, machineIdentifier, attempts))
            }
        }
        guard let first = failures.first else { throw .noServerFound }
        if failures.count == 1 {
            throw .serverUnreachable(name: first.name, machineIdentifier: first.machineIdentifier, attempts: first.attempts)
        }
        throw .serverUnreachable(
            name: failures.map(\.name).joined(separator: ", "),
            machineIdentifier: first.machineIdentifier,
            attempts: failures.flatMap(\.attempts)
        )
    }
}
