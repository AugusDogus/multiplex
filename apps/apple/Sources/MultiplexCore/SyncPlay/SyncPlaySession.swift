import Foundation

/// A viewer's seat in a Watch Together room.
public struct Seat: Sendable, Equatable, Identifiable {
    public let username: String
    public let isReady: Bool?
    public var id: String { username }
}

/// Direct SyncPlay 1.6.4 peer over `syncplay.plex.tv` (or the emulator). Holds the arbitrated
/// playback state, seats, the bounded chat log and recent reactions. Every inbound frame is
/// decoded at the boundary, reduced, then published on `events`.
public actor SyncPlaySession {
    public enum Event: Sendable, Equatable {
        case welcome(username: String)
        case seats([Seat])
        case playback(SyncplayOutcome, setBy: String?)
        case chat(ChatMessage)
        case reaction(Reaction)
        case protocolError(String)
        case closed(reason: String)
    }

    public struct Options: Sendable {
        public let url: URL
        /// Emulator only: live SyncPlay must never see the Plex token.
        public let token: String?
        public let room: String
        public let username: String
        public let maxMessages: Int
        public let maxReactions: Int
        public let drift: DriftConfig
        public let timeout: Duration
        /// Measured player position, so heartbeats correct real drift rather than modelled drift.
        public let localPositionMs: (@Sendable () async -> UInt64?)?

        public init(
            url: URL,
            token: String?,
            room: String,
            username: String,
            maxMessages: Int,
            maxReactions: Int,
            drift: DriftConfig = .standard,
            timeout: Duration = .seconds(8),
            localPositionMs: (@Sendable () async -> UInt64?)? = nil
        ) {
            self.url = url
            self.token = token
            self.room = room
            self.username = username
            self.maxMessages = maxMessages
            self.maxReactions = maxReactions
            self.drift = drift
            self.timeout = timeout
            self.localPositionMs = localPositionMs
        }
    }

    private enum Link {
        case idle
        case open(any WebSocketConnection)
        case closed
    }

    private enum Handshake: Sendable {
        case joined
        case failed(PlexError)
        case timedOut
    }

    public nonisolated let events: AsyncStream<Event>
    private let continuation: AsyncStream<Event>.Continuation
    private let options: Options
    private let transport: any WebSocketTransport
    private let now: @Sendable () -> UInt64

    public private(set) var machine: SyncplayMachine
    public private(set) var social: SocialLog
    private var seatsByName: [String: Seat] = [:]
    private var link: Link = .idle
    private var receiveTask: Task<Void, Never>?
    private var counter: UInt64 = 0
    private var authoritative = false

    /// Whether the room has an authoritative timeline: a numbered command, or a live counter-only
    /// State (which never carries `commandId`) that is already playing or past the start.
    public var hasAuthoritativeState: Bool { authoritative || machine.commandID > 0 }

    public init(
        options: Options,
        transport: any WebSocketTransport = URLSessionWebSocketTransport(),
        now: @escaping @Sendable () -> UInt64 = SyncPlaySession.wallClockMs
    ) {
        (events, continuation) = AsyncStream.makeStream(of: Event.self, bufferingPolicy: .bufferingNewest(256))
        self.options = options
        self.transport = transport
        self.now = now
        machine = SyncplayMachine(localDeviceID: options.username, lastUpdateMs: now(), drift: options.drift)
        social = SocialLog(maxMessages: options.maxMessages, maxReactions: options.maxReactions)
    }

    public static func wallClockMs() -> UInt64 {
        UInt64(max(0, Date().timeIntervalSince1970 * 1000))
    }

    public var seats: [Seat] { seatsByName.values.sorted { $0.username < $1.username } }
    public var isOpen: Bool { if case .open = link { true } else { false } }

    // MARK: Lifecycle

    /// Opens the socket, says Hello, and resolves once the server answers Hello and the room's
    /// current State (then this peer is in sync).
    public func connect() async throws(PlexError) {
        let url = try PlexURL.make(
            options.url,
            path: options.url.path.isEmpty ? "/" : options.url.path,
            items: options.token.map { [("X-Plex-Token", $0)] } ?? [],
            operation: "Open SyncPlay socket"
        )
        let connection = try await transport.connect(url: url, headers: [:])
        let timeout = options.timeout
        let result = await withTaskGroup(of: Handshake.self) { group in
            group.addTask { await self.handshake(connection) }
            group.addTask {
                try? await Task.sleep(for: timeout)
                return .timedOut
            }
            let first = await group.next() ?? .timedOut
            if case .timedOut = first { await connection.close() }
            group.cancelAll()
            return first
        }
        switch result {
        case .joined:
            link = .open(connection)
            receiveTask = Task { await self.receiveLoop(connection) }
        case let .failed(error):
            link = .closed
            await connection.close()
            throw error
        case .timedOut:
            link = .closed
            let ms = UInt64(clamping: timeout.components.seconds) * 1000
                + UInt64(clamping: timeout.components.attoseconds / 1_000_000_000_000_000)
            throw .syncPlay(.timeout(room: options.room, waitedMs: ms))
        }
    }

    private func handshake(_ connection: any WebSocketConnection) async -> Handshake {
        do throws(PlexError) {
            try await connection.send(text: SyncPlayFrames.hello(username: options.username, room: options.room))
            try await connection.send(text: SyncPlayFrames.list())
            var welcomed = false
            while !Task.isCancelled {
                guard let frame = try await nextFrame(connection) else { continue }
                if case .hello = frame { welcomed = true }
                await receive(frame, on: connection)
                if welcomed, case .state = frame { return .joined }
            }
            return .timedOut
        } catch {
            return .failed(.syncPlay(.connectFailed(room: options.room, reason: error.description)))
        }
    }

    private func receiveLoop(_ connection: any WebSocketConnection) async {
        while !Task.isCancelled {
            do throws(PlexError) {
                if let frame = try await nextFrame(connection) { await receive(frame, on: connection) }
            } catch {
                if case .open = link { link = .closed }
                continuation.yield(.closed(reason: error.description))
                return
            }
        }
    }

    /// Reads one message; undecodable frames are reported and skipped rather than fatal.
    private func nextFrame(_ connection: any WebSocketConnection) async throws(PlexError) -> SyncPlayFrames.Inbound? {
        let text: String
        switch try await connection.receive() {
        case let .text(value): text = value
        case let .data(data): text = String(decoding: data, as: UTF8.self)
        }
        do throws(PlexError) {
            return try SyncPlayFrames.decode(text)
        } catch {
            continuation.yield(.protocolError(error.description))
            return nil
        }
    }

    /// Drops the socket and rejoins. Playback state is kept; the server replays state and chat.
    public func reconnect() async throws(PlexError) {
        await disconnect()
        try await connect()
    }

    public func close() async {
        await disconnect()
        continuation.yield(.closed(reason: "Left room"))
        continuation.finish()
    }

    private func disconnect() async {
        receiveTask?.cancel()
        receiveTask = nil
        machine.abandonClaim()
        if case let .open(connection) = link { await connection.close() }
        link = .closed
    }

    // MARK: Inbound

    /// Arbiter event for a State frame, or `nil` when a counter-only frame carries nothing new.
    /// Live counter-only frames: a server counter means a peer changed playback; a client
    /// counter acknowledges our own command; anything else is a heartbeat for the current state.
    static func remoteEvent(
        for state: SyncPlayFrames.State,
        machine: SyncplayMachine,
        username: String,
        nowMs: UInt64,
        localPositionMs: UInt64?
    ) -> SyncplayEvent? {
        let from: String?
        let commandID: UInt64
        if let explicit = state.commandId {
            (from, commandID) = (state.playstate.setBy, explicit)
        } else if state.serverAck > 0 {
            (from, commandID) = (state.playstate.setBy, machine.commandID == .max ? .max : machine.commandID + 1)
        } else if state.clientAck > 0 {
            // Only the ack naming our current claim confirms it; older acks are stale.
            guard state.clientAck == machine.commandID else { return nil }
            (from, commandID) = (username, machine.commandID)
        } else if machine.authority == .claimed {
            return nil
        } else {
            (from, commandID) = (state.playstate.setBy, machine.commandID)
        }
        return .remoteState(
            nowMs: nowMs,
            fromDeviceID: from,
            commandID: commandID,
            paused: state.playstate.paused,
            positionMs: state.positionMs,
            localPositionMs: localPositionMs
        )
    }

    private func receive(_ frame: SyncPlayFrames.Inbound, on connection: any WebSocketConnection) async {
        switch frame {
        case let .hello(hello):
            continuation.yield(.welcome(username: hello.username))
        case let .state(state):
            // Answer every counter-only tick (and server changes) so the live server keeps us in sync.
            if state.commandId == nil || state.serverAck > 0 {
                await reply(
                    try SyncPlayFrames.serverAck(state.serverAck, paused: state.playstate.paused, positionMs: state.positionMs, ping: state.ping, nowMs: now()),
                    on: connection
                )
            }
            if state.commandId.map({ $0 > 0 }) ?? (!state.playstate.paused || state.positionMs > 0) { authoritative = true }
            let measured = await options.localPositionMs?()
            guard let event = Self.remoteEvent(for: state, machine: machine, username: options.username, nowMs: now(), localPositionMs: measured) else {
                return
            }
            let outcome = machine.apply(event)
            continuation.yield(.playback(outcome, setBy: state.playstate.setBy))
        case let .set(set):
            for (username, entry) in set.user ?? [:] {
                if entry.event?.left == true {
                    seatsByName[username] = nil
                } else if entry.event?.joined == true, seatsByName[username] == nil {
                    seatsByName[username] = Seat(username: username, isReady: nil)
                }
            }
            if let ready = set.ready {
                seatsByName[ready.username] = Seat(username: ready.username, isReady: ready.isReady)
            }
            continuation.yield(.seats(seats))
        case let .list(rooms):
            let members = rooms[options.room] ?? [:]
            seatsByName = Dictionary(uniqueKeysWithValues: members.map { ($0.key, Seat(username: $0.key, isReady: $0.value.isReady)) })
            continuation.yield(.seats(seats))
        case let .chat(frame):
            let message = ChatMessage(
                id: frame.id,
                userID: frame.userId,
                author: frame.displayAuthor,
                body: frame.body ?? "",
                sentAtMs: frame.sentAtMs ?? now()
            )
            if social.push(message) { continuation.yield(.chat(message)) }
        case let .reaction(frame):
            let reaction = Reaction(
                id: frame.id,
                userID: frame.userId,
                author: frame.displayAuthor,
                emoji: frame.emoji ?? "",
                sentAtMs: frame.sentAtMs ?? now()
            )
            if social.push(reaction) { continuation.yield(.reaction(reaction)) }
        case let .error(payload):
            continuation.yield(.protocolError("Server rejected a frame: \(payload)"))
        case let .ping(value):
            await reply(try SyncPlayFrames.pong(value), on: connection)
        case .pong:
            break
        }
    }

    /// Best-effort protocol reply (Pong, server acks); a failure surfaces as a protocol error.
    private func reply(_ frame: @autoclosure () throws(PlexError) -> String, on connection: any WebSocketConnection) async {
        do throws(PlexError) {
            try await connection.send(text: frame())
        } catch {
            continuation.yield(.protocolError(error.description))
        }
    }

    // MARK: Outbound

    private func send(_ frame: String) async throws(PlexError) {
        guard case let .open(connection) = link else { throw .syncPlay(.notConnected(room: options.room)) }
        try await connection.send(text: frame)
    }

    private func command(_ event: SyncplayEvent) async throws(PlexError) {
        let outcome = machine.apply(event)
        continuation.yield(.playback(outcome, setBy: options.username))
        if case let .broadcast(commandID, paused, positionMs) = outcome.action {
            try await send(SyncPlayFrames.state(commandID: commandID, paused: paused, positionMs: positionMs, doSeek: true, nowMs: now()))
        }
    }

    public func seek(to positionMs: UInt64) async throws(PlexError) {
        try await command(.localSeek(nowMs: now(), positionMs: positionMs))
    }

    public func setPaused(_ paused: Bool, at positionMs: UInt64) async throws(PlexError) {
        let t = now()
        try await command(paused ? .localPause(nowMs: t, positionMs: positionMs) : .localPlay(nowMs: t, positionMs: positionMs))
    }

    public func setReady(_ isReady: Bool) async throws(PlexError) {
        try await send(SyncPlayFrames.ready(isReady))
    }

    public func refreshSeats() async throws(PlexError) {
        try await send(SyncPlayFrames.list())
    }

    public func sendChat(_ body: String) async throws(PlexError) {
        try await send(SyncPlayFrames.chat(id: nextID(), body: body, nowMs: now()))
    }

    public func react(_ emoji: String) async throws(PlexError) {
        try await send(SyncPlayFrames.reaction(id: nextID(), emoji: emoji, nowMs: now()))
    }

    private func nextID() -> String {
        counter += 1
        return "\(options.username)-\(now())-\(counter)"
    }
}
