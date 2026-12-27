import Foundation
import Testing
@testable import MultiplexCore

/// Which advertised connection wins, and how soon, when others are slow, dead or impostors.
@Suite("Discovery connect grace") struct ConnectGraceTests {
    /// Answers `/identity` per host after a delay, with a machine ID (`nil` is unreachable).
    private actor SlowHTTP: HTTPTransport {
        struct Probe { let after: Duration; var machine: String? = "machine-1" }
        private let probes: [String: Probe]
        private(set) var cancelled: Set<String> = []
        private(set) var sentToken = false

        init(_ probes: [String: Probe]) { self.probes = probes }

        func send(_ request: HTTPRequest, operation: String) async throws(PlexError) -> HTTPResponse {
            if request.headers["X-Plex-Token"] != nil { sentToken = true }
            let host = request.url.host ?? ""
            guard let probe = probes[host] else { throw .transport(operation: operation, url: host, reason: "no probe") }
            do {
                try await Task.sleep(for: probe.after)
            } catch {
                cancelled.insert(host)
                // What URLSession's `URLError.cancelled` becomes.
                throw .transport(operation: operation, url: host, reason: "cancelled")
            }
            guard let machine = probe.machine else { throw .transport(operation: operation, url: host, reason: "timed out") }
            return HTTPResponse(status: 200, body: Data(#"{"MediaContainer":{"machineIdentifier":"\#(machine)"}}"#.utf8))
        }
    }

    /// `/identity` gives up on a dead address after this long.
    private static let dead = SlowHTTP.Probe(after: .seconds(4), machine: nil)
    /// Sooner than waiting for a dead address, with room for a busy machine.
    private static let withoutTheDead = Duration.seconds(3)

    private static func resource(_ uris: [String]) -> ServerResource {
        ServerResource(name: "Den", clientIdentifier: "machine-1", accessToken: "secret", connections: uris.map { uri in
            ServerConnection(scheme: "https", address: "a", port: 32400, uri: uri, local: uri.contains("lan"), relay: uri.contains("relay"))
        })
    }

    private func connect(_ probes: [String: SlowHTTP.Probe]) async throws -> (host: String?, took: Duration, http: SlowHTTP) {
        let http = SlowHTTP(probes)
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        var host: String?
        let took = try await ContinuousClock().measure {
            host = try await Discovery.connect(ctx, resource: Self.resource(probes.keys.map { "https://\($0):32400" }), token: "t").uri.host
        }
        return (host, took, http)
    }

    @Test func aDeadBetterRankedAddressCostsTheGraceNotItsTimeout() async throws {
        let result = try await connect(["lan": Self.dead, "remote": .init(after: .milliseconds(20))])
        #expect(result.host == "remote")
        #expect(result.took >= .milliseconds(300) && result.took < Self.withoutTheDead)
        #expect(await result.http.cancelled == ["lan"])
        #expect(await !result.http.sentToken)
    }

    @Test func theBestRankedAddressWinsWithoutWaitingForWorseOnes() async throws {
        let result = try await connect(["lan": .init(after: .milliseconds(20)), "remote": Self.dead, "relay": Self.dead])
        #expect(result.host == "lan")
        #expect(result.took < Self.withoutTheDead)
    }

    @Test func aBetterRankedAddressThatAnswersWithinTheGraceStillWins() async throws {
        #expect(try await connect(["lan": .init(after: .milliseconds(150)), "remote": .init(after: .milliseconds(5))]).host == "lan")
    }

    @Test func anImpostorNeverWinsHoweverFast() async throws {
        #expect(try await connect(["lan": .init(after: .milliseconds(5), machine: "impostor"), "remote": .init(after: .milliseconds(100))]).host == "remote")
    }

    @Test func aRelayWaitsForAPendingDirectAddressPastTheGrace() async throws {
        let result = try await connect(["remote": .init(after: .milliseconds(700)), "relay": .init(after: .milliseconds(5))])
        #expect(result.host == "remote")
    }

    @Test func aRelayWinsAsSoonAsEveryDirectAddressHasFailed() async throws {
        let result = try await connect([
            "lan": .init(after: .milliseconds(400), machine: nil), "remote": .init(after: .milliseconds(450), machine: nil), "relay": .init(after: .milliseconds(5)),
        ])
        #expect(result.host == "relay")
        #expect(result.took >= .milliseconds(450) && result.took < Self.withoutTheDead)
    }

    @Test func plainHTTPNeverDisplacesAPendingHTTPSAddress() throws {
        let relay = ServerConnection(scheme: "https", address: "a", port: 1, uri: "https://relay:1", local: false, relay: true)
        let lan = ServerConnection(scheme: "http", address: "a", port: 1, uri: "http://lan:1", local: true, relay: false)
        let server = try Discovery.verify(resource: Self.resource([]), connection: lan, observedMachineIdentifier: "machine-1", policy: .allowExplicitLANHTTP, fallbackToken: "t")
        let ordered: [Candidate] = [.attempt(relay), .attempt(lan)]
        #expect(Discovery.settle(ordered, [nil, .verified(server)], graceOver: true) == nil)
        let failed = Discovery.CandidateOutcome.attempt(ConnectionAttempt(uri: relay.uri, outcome: "unreachable"))
        #expect(Discovery.settle(ordered, [failed, .verified(server)], graceOver: false) == server)
    }

    @Test func cancellingTheCallerCancelsEveryProbeAndSurfacesAsCancelled() async throws {
        let http = SlowHTTP(["lan": Self.dead, "remote": Self.dead])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        let call = Task { () -> PlexError? in
            do throws(PlexError) {
                _ = try await Discovery.connect(ctx, resource: Self.resource(["https://lan:32400", "https://remote:32400"]), token: "t")
                return nil
            } catch { return error }
        }
        try await Task.sleep(for: .milliseconds(100))
        call.cancel()
        guard case .cancelled = await call.value else { Issue.record("expected cancelled"); return }
        #expect(await http.cancelled == ["lan", "remote"])
    }
}
