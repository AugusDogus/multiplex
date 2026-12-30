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

    /// Only the address itself is needed to try it.
    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        scheme = try c.decodeIfPresent(String.self, forKey: .scheme) ?? ""
        address = try c.decodeIfPresent(String.self, forKey: .address) ?? ""
        port = try c.decodeIfPresent(Int.self, forKey: .port) ?? 0
        uri = try c.decode(String.self, forKey: .uri)
        local = try c.decodeIfPresent(Bool.self, forKey: .local) ?? false
        relay = try c.decodeIfPresent(Bool.self, forKey: .relay) ?? false
        ipv6 = try c.decodeIfPresent(Bool.self, forKey: .ipv6)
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

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        name = try c.decode(String.self, forKey: .name)
        product = try c.decodeIfPresent(String.self, forKey: .product) ?? ""
        provides = try c.decode(String.self, forKey: .provides)
        clientIdentifier = try c.decode(String.self, forKey: .clientIdentifier)
        accessToken = try c.decodeIfPresent(String.self, forKey: .accessToken)
        httpsRequired = try c.decodeIfPresent(Bool.self, forKey: .httpsRequired)
        owned = try c.decodeIfPresent(Bool.self, forKey: .owned)
        connections = try c.decodeIfPresent([ServerConnection].self, forKey: .connections) ?? []
    }

    public var isMediaServer: Bool { provides.split(separator: ",").contains("server") }
}

/// A Plex Media Server whose `/identity` answered with the machine ID plex.tv advertised.
public struct VerifiedServer: Codable, Sendable, Equatable, Identifiable {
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
        return try await ctx.json(op, url: url, as: Listing<ServerResource>.self, token: token).elements.filter(\.isMediaServer)
    }

    private struct Identity: Decodable {
        struct Container: Decodable { let machineIdentifier: String }
        let MediaContainer: Container
    }

    /// How one candidate's probe ended.
    enum CandidateOutcome: Sendable {
        case verified(VerifiedServer)
        case attempt(ConnectionAttempt)
        case cancelled(String)
    }

    /// How long a verified connection waits for better-ranked ones still being probed.
    static let grace: Duration = .milliseconds(300)

    /// The server to use now, or `nil` to keep waiting. `outcomes` are the probes of `ordered`,
    /// `nil` while pending. The best verified probe wins at once when nothing ranked above it is
    /// pending, and otherwise once the grace is over. A relay (bandwidth-capped) or plain HTTP
    /// never wins that way over a pending probe of a better tier.
    static func settle(_ ordered: [Candidate], _ outcomes: [CandidateOutcome?], graceOver: Bool) -> VerifiedServer? {
        func tier(_ index: Int) -> Int {
            // A refused candidate is never probed, so it settles at once and its tier never matters.
            if case let .attempt(connection) = ordered[index] { connection.priority } else { .max }
        }
        for (index, outcome) in outcomes.enumerated() {
            guard case let .verified(server) = outcome else { continue }
            let pending = outcomes[..<index].indices.filter { outcomes[$0] == nil }
            let isDirectHTTPS = tier(index) <= 1
            let wins = pending.isEmpty || (graceOver && (isDirectHTTPS || pending.allSatisfy { tier($0) == tier(index) }))
            return wins ? server : nil
        }
        return nil
    }

    /// Probes every eligible candidate at once and returns the best one that verifies, without
    /// waiting out dead addresses: see `settle` for when a probe wins. The probes that lose are
    /// cancelled.
    public static func connect(_ ctx: PlexContext, resource: ServerResource, token: String, timeout: Duration = .seconds(4)) async throws(PlexError) -> VerifiedServer {
        let policy = ctx.endpoints.connectionPolicy
        let ordered = candidates(for: resource, policy: policy)

        enum Event: Sendable {
            case settled(Int, CandidateOutcome)
            case graceOver
        }

        let (winner, results) = await withTaskGroup(of: Event.self) { group in
            for (index, candidate) in ordered.enumerated() {
                group.addTask {
                    switch candidate {
                    case let .refused(uri, reason):
                        return .settled(index, .attempt(ConnectionAttempt(uri: uri, outcome: reason)))
                    case let .attempt(connection):
                        do throws(PlexError) {
                            guard let base = URL(string: connection.uri) else {
                                throw PlexError.invalidURL(operation: "Verify Plex Media Server identity", value: connection.uri)
                            }
                            let op = "Verify Plex Media Server identity"
                            // Unauthenticated: no token goes anywhere until the machine ID is verified.
                            let url = try PlexURL.make(base, path: "/identity", operation: op)
                            let identity = try await ctx.json(op, url: url, as: Identity.self, timeout: timeout)
                            let verified = try verify(
                                resource: resource,
                                connection: connection,
                                observedMachineIdentifier: identity.MediaContainer.machineIdentifier,
                                policy: policy,
                                fallbackToken: token
                            )
                            return .settled(index, .verified(verified))
                        } catch .cancelled(let operation) {
                            return .settled(index, .cancelled(operation))
                        } catch let .machineIdentifierMismatch(expected, actual) {
                            return .settled(index, .attempt(ConnectionAttempt(uri: connection.uri, outcome: "machine ID mismatch: expected \(expected), got \(actual)")))
                        } catch {
                            let answered = if case .httpStatus = error { true } else { false }
                            return .settled(index, .attempt(ConnectionAttempt(uri: connection.uri, outcome: "unreachable: \(error.description)", answered: answered)))
                        }
                    }
                }
            }
            var outcomes = [CandidateOutcome?](repeating: nil, count: ordered.count)
            var graceStarted = false
            var graceOver = false
            for await event in group {
                switch event {
                case let .settled(index, outcome): outcomes[index] = outcome
                case .graceOver: graceOver = true
                }
                if let server = settle(ordered, outcomes, graceOver: graceOver) {
                    group.cancelAll()
                    return (VerifiedServer?.some(server), outcomes)
                }
                if !graceStarted, case .settled(_, .verified) = event {
                    graceStarted = true
                    group.addTask {
                        try? await Task.sleep(for: grace)
                        return .graceOver
                    }
                }
            }
            return (nil, outcomes)
        }
        if let winner { return winner }

        var attempts: [ConnectionAttempt] = []
        for outcome in results {
            switch outcome {
            case let .attempt(attempt):
                attempts.append(attempt)
            case let .cancelled(op):
                throw .cancelled(operation: op)
            case .verified, nil:
                break
            }
        }
        // URLSession reports a cancelled probe as unreachable; the caller must see the cancellation.
        if Task.isCancelled { throw .cancelled(operation: "Verify Plex Media Server identity") }
        throw .serverUnreachable(name: resource.name, machineIdentifier: resource.clientIdentifier, attempts: attempts)
    }

    /// Why `server` cannot be used now; `nil` when it answers. One that is starting can say who it is
    /// before it can do anything else, so it is asked for its libraries too.
    public static func check(_ ctx: PlexContext, _ server: VerifiedServer, timeout: Duration = .seconds(4)) async -> ReachWhy? {
        let ctx = ctx.unwatched, op = "Look for \(server.name)"
        do throws(PlexError) {
            let identity = try await ctx.json(op, url: PlexURL.make(server.uri, path: "/identity", operation: op), as: Identity.self, timeout: timeout)
            guard identity.MediaContainer.machineIdentifier == server.machineIdentifier else { return .server }
            _ = try await ctx.send(op, url: PlexURL.make(server.uri, path: "/library/sections", operation: op), token: server.accessToken, timeout: timeout)
            return nil
        } catch .transport, .cancelled {
            return .server
        } catch let error {
            return error.isTransient ? .serverError : nil
        }
    }

    /// The same for a server that did not answer `tries` times: a slow one gets longer each time, and the
    /// first time one lost request does not count.
    public static func check(_ ctx: PlexContext, _ server: VerifiedServer, tries: Int) async -> ReachWhy? {
        let timeout = ReconnectTiming.identityTimeout(tries)
        let began = ContinuousClock.now
        let why = await check(ctx, server, timeout: timeout)
        guard why != nil, tries == 0, ContinuousClock.now - began < .seconds(1) else { return why }
        try? await Task.sleep(for: .seconds(1))
        return await check(ctx, server, timeout: timeout)
    }

    /// Asks every media server of the account who it is, owned servers first.
    public static func survey(_ ctx: PlexContext, token: String, timeout: Duration = .seconds(4)) async throws(PlexError) -> ServerSurvey {
        let servers = try await resources(ctx, token: token)
        guard !servers.isEmpty else { throw .noServerFound }
        // Stable partition: owned servers first, preserving plex.tv order within each group.
        let ordered = servers.filter { $0.owned == true } + servers.filter { $0.owned != true }

        let results = await withTaskGroup(of: (Int, Result<VerifiedServer, PlexError>).self) { group in
            for (offset, resource) in ordered.enumerated() {
                group.addTask {
                    do throws(PlexError) {
                        return (offset, .success(try await connect(ctx, resource: resource, token: token, timeout: timeout)))
                    } catch {
                        return (offset, .failure(error))
                    }
                }
            }
            var collected: [(Int, Result<VerifiedServer, PlexError>)] = []
            for await entry in group { collected.append(entry) }
            return collected.sorted { $0.0 < $1.0 }.map(\.1)
        }

        var survey = ServerSurvey(verified: [], unreachable: [])
        for (resource, result) in zip(ordered, results) {
            switch result {
            case let .success(server):
                survey.verified.append(server)
            case let .failure(.cancelled(operation)):
                throw .cancelled(operation: operation)
            case let .failure(error):
                let attempts = if case let .serverUnreachable(_, _, attempts) = error { attempts } else { [ConnectionAttempt]() }
                survey.unreachable.append(UnreachableServer(name: resource.name, machineIdentifier: resource.clientIdentifier, attempts: attempts))
            }
        }
        return survey
    }
}

/// The account's servers, by whether each said who it is.
public struct ServerSurvey: Sendable, Equatable {
    public var verified: [VerifiedServer]
    public var unreachable: [UnreachableServer]
}

/// A server that did not prove to be the one plex.tv advertised, on any of its connections.
public struct UnreachableServer: Sendable, Equatable {
    public let name: String
    public let machineIdentifier: String
    public let attempts: [ConnectionAttempt]

    /// Whether something answered at one of its addresses, only not as it should.
    public var answered: Bool { attempts.contains(where: \.answered) }
}
