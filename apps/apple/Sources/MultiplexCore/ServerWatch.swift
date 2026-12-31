import Foundation
import Observation
import Synchronization

/// Sends what the app asks, and notices when the server in use does not answer: a request that fails or
/// takes long gives reason for doubt. While the server is known to be away nothing more is sent to it, so
/// no page waits for what will not come. What pages are made of is kept on the way.
public final class ServerPulse: HTTPTransport {
    private struct State {
        var server: URL?
        var isAway = false
        var onDoubt: (@Sendable () -> Void)?
    }

    let base: any HTTPTransport
    /// How long a request may take before the server is doubted.
    private let patience: Duration
    private let keeper: PageKeeper?
    private let state = Mutex(State())

    public init(_ base: any HTTPTransport = URLSessionHTTPTransport(), patience: Duration = .seconds(4), keeper: PageKeeper? = nil) {
        self.base = base
        self.keeper = keeper
        self.patience = patience
    }

    /// Looks after `server` from now on, or after none.
    func follow(_ server: URL?, onDoubt: (@Sendable () -> Void)? = nil) {
        state.withLock { $0 = State(server: server, onDoubt: onDoubt) }
    }

    func found(isAway: Bool) { state.withLock { $0.isAway = isAway } }

    public func send(_ request: HTTPRequest, operation: String) async throws(PlexError) -> HTTPResponse {
        let now = state.withLock { state in
            state.server.map { PlexURL.sameOrigin($0, request.url) } == true ? (isAway: state.isAway, doubt: state.onDoubt) : nil
        }
        guard let now else { return try await pass(request, operation) }
        // It is asked at its own pace, whatever pages and players want of it meanwhile.
        if now.isAway {
            throw .transport(operation: operation, url: request.url.absoluteString, reason: "the server did not answer just before")
        }
        let slow = Task { [patience] in
            try? await Task.sleep(for: patience)
            if !Task.isCancelled { now.doubt?() }
        }
        defer { slow.cancel() }
        do throws(PlexError) {
            let response = try await pass(request, operation)
            if response.status >= 500 { now.doubt?() }
            return response
        } catch {
            if error.isTransient { now.doubt?() }
            throw error
        }
    }

    private func pass(_ request: HTTPRequest, _ operation: String) async throws(PlexError) -> HTTPResponse {
        let response = try await base.send(request, operation: operation)
        keeper?.keep(response, for: request)
        return response
    }
}

extension PlexContext {
    /// The same context for asking a server whether it is there, also while it is known to be away.
    var unwatched: PlexContext {
        guard let pulse = transport as? ServerPulse else { return self }
        return PlexContext(endpoints: endpoints, identity: identity, transport: pulse.base)
    }
}

/// Knows whether the server in use answers. One that does is never asked: only a reason for doubt starts
/// the asking, and it goes on until the server answers.
@MainActor
@Observable
public final class ServerWatch {
    /// Why the server cannot be reached and when it is tried again; `nil` while it answers, also when only
    /// one request was lost.
    public private(set) var away: Reaching?
    /// The server turned out to be away.
    @ObservationIgnored public var onAway: (() -> Void)?
    /// The server answers, and whether it was away before.
    @ObservationIgnored public var onAnswer: ((_ wasAway: Bool) -> Void)?
    @ObservationIgnored private let pulse: ServerPulse?
    @ObservationIgnored private let timer: Reconnect<Void>.Timer
    @ObservationIgnored private let check: @MainActor (VerifiedServer, Int) async -> ReachWhy?
    @ObservationIgnored private var followed: (server: VerifiedServer, others: [VerifiedServer], user: String?)?
    @ObservationIgnored private var link: Reconnect<Void>?

    /// Whether the server is known to be away, or in doubt.
    public var isDoubted: Bool { link != nil }

    public convenience init(_ context: PlexContext) {
        self.init(pulse: context.transport as? ServerPulse) { server, tries in await Discovery.check(context, server, tries: tries) }
    }

    init(pulse: ServerPulse? = nil, timer: Reconnect<Void>.Timer = .system, check: @escaping @MainActor (VerifiedServer, Int) async -> ReachWhy?) {
        self.pulse = pulse
        self.timer = timer
        self.check = check
    }

    /// Looks after `server` from now on, which answered just now, or after none.
    /// - Parameter others: The account's other servers.
    public func follow(_ server: VerifiedServer?, others: [VerifiedServer] = [], user: String? = nil) {
        link?.stop()
        link = nil
        away = nil
        followed = server.map { ($0, others.filter { $0.machineIdentifier != server?.machineIdentifier }, user) }
        pulse?.follow(server?.uri) { [weak self] in
            Task { @MainActor in
                guard let self, self.followed?.server == server else { return }
                self.doubt()
            }
        }
    }

    /// Asks the server whether it is there, unless it is being asked already.
    public func doubt() {
        guard let followed, link == nil else { return }
        let (server, others, user) = followed
        let servers = [ServerChoice(server, reachable: false)] + others.map { ServerChoice($0, reachable: true) }
        let link = Reconnect<Void>(
            Reaching(server: server.name, user: user),
            timer: timer,
            attempt: { [check] tries in
                await check(server, tries).map { .failed(Unreached($0, server: servers.first, servers: servers)) } ?? .opened(())
            },
            onChange: { [weak self] in self?.heard($0) },
            onOpened: { [weak self] in self?.answered() },
            onRefused: {}
        )
        self.link = link
        link.start()
    }

    /// The viewer wants something of a server that is away, and does not wait for the next try. Nothing else
    /// may call this: a page that did would ask without end.
    public func viewerAsks() { if away != nil { link?.again() } }

    /// The network is back: a try from before that says nothing.
    public func again() { link?.again(restart: true) }

    /// Something else got an answer, such as the player: there is nothing left to ask.
    public func heardFromServer() {
        guard let link else { return }
        link.stop()
        answered()
    }

    private func heard(_ state: Reaching) {
        guard state.failure != nil else { return }
        let isNew = away == nil
        away = state
        guard isNew else { return }
        pulse?.found(isAway: true)
        onAway?()
    }

    private func answered() {
        let wasAway = away != nil
        link = nil
        away = nil
        pulse?.found(isAway: false)
        onAnswer?(wasAway)
    }
}
