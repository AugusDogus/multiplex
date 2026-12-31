import Foundation

/// A viewer's seat in a Watch Together room.
public struct Seat: Sendable, Equatable, Identifiable {
    public let username: String
    public let isReady: Bool?
    public var id: String { username }

    /// Whether this is a seat of the person who joins as `name`: SyncPlay gives their second device
    /// the same name with underscores.
    public func isSeat(of name: String) -> Bool {
        Self.bare(username) == Self.bare(name)
    }

    /// The name without the underscores SyncPlay appends to one already taken.
    static func bare(_ name: String) -> String {
        String(name.reversed().drop { $0 == "_" }.reversed())
    }
}

/// Direct SyncPlay 1.6.4 peer over `syncplay.plex.tv` (or the emulator). Holds the arbitrated
/// playback state and seats. Every inbound frame is decoded at the boundary, reduced, then
/// published on `events`.
public actor SyncPlaySession {
    public enum Event: Sendable, Equatable {
        case welcome(username: String)
        case seats([Seat])
        case playback(SyncplayOutcome, setBy: String?)
        case protocolError(String)
        case closed(reason: String)
    }

    public struct Options: Sendable {
        public let url: URL
        /// Emulator only: live SyncPlay must never see the Plex token.
        public let token: String?
        public let room: String
        /// The name to ask for. The server answers `Hello` with the one it gave: `machine.localDeviceID`.
        public let username: String
        public let drift: DriftConfig
        public let timeout: Duration
        public let liveness: SyncPlayLivenessConfig
        /// `server://...` URI of what the room plays, announced with `Set.file` after `Hello`.
        public let sourceUri: String?
        /// Dialect of the socket; detected from `url`'s host unless given.
        public let wire: SyncPlayWire
        /// Measured player position, so heartbeats correct real drift rather than modelled drift.
        public let localPositionMs: (@Sendable () async -> UInt64?)?

        public init(
            url: URL,
            token: String?,
            room: String,
            username: String,
            drift: DriftConfig = .standard,
            timeout: Duration = .seconds(8),
            localPositionMs: (@Sendable () async -> UInt64?)? = nil,
            liveness: SyncPlayLivenessConfig = .standard,
            sourceUri: String? = nil,
            wire: SyncPlayWire? = nil
        ) {
            self.url = url
            self.token = token
            self.room = room
            self.username = username
            self.drift = drift
            self.timeout = timeout
            self.liveness = liveness
            self.localPositionMs = localPositionMs
            self.sourceUri = sourceUri
            self.wire = wire ?? SyncPlayWire.detect(host: url.host)
        }
    }

    private enum Link {
        case idle
        case open(any WebSocketConnection, id: UInt64)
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
    public private(set) var watchdog: SyncPlayLivenessWatchdog
    private var seatsByName: [String: Seat] = [:]
    private var link: Link = .idle
    private var connectionID: UInt64 = 0
    /// Bumped by every disconnect, so a handshake still running then cannot reopen the room.
    private var generation: UInt64 = 0
    private var receiveTask: Task<Void, Never>?
    private var watchdogTask: Task<Void, Never>?
    private var authoritative = false
    private var latency = Latency()
    /// Whether anybody in the room has a picture, as far as they say.
    private var standstill = Standstill.someone

    /// Where this seat takes the room back to, now that its picture is there again after its own server was
    /// gone; `nil` when it joins the room where it is.
    public func goesBackTo() -> UInt64? { standstill.goesBackTo(nowMs: now()) }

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
        let startedMs = now()
        machine = SyncplayMachine(localDeviceID: options.username, lastUpdateMs: startedMs, drift: options.drift)
        watchdog = SyncPlayLivenessWatchdog(config: options.liveness, startedAtMs: startedMs)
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
        if case .open = link {
            await disconnect()
        }
        let url = try PlexURL.make(
            options.url,
            path: options.url.path.isEmpty ? "/" : options.url.path,
            items: options.token.map { [("X-Plex-Token", $0)] } ?? [],
            operation: "Open SyncPlay socket"
        )
        latency = Latency()
        let started = generation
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
        guard generation == started else {
            await connection.close()
            throw .cancelled(operation: "Join SyncPlay room \(options.room)")
        }
        switch result {
        case .joined:
            connectionID += 1
            let activeID = connectionID
            watchdog.reset(nowMs: now())
            link = .open(connection, id: activeID)
            receiveTask = Task { await self.receiveLoop(connection, connectionID: activeID) }
            watchdogTask = Task { await self.watchdogLoop(connection, connectionID: activeID) }
        case let .failed(error):
            link = .closed
            _ = machine.rollbackUnacknowledgedClaim()
            await connection.close()
            throw error
        case .timedOut:
            link = .closed
            _ = machine.rollbackUnacknowledgedClaim()
            let ms = UInt64(clamping: timeout.components.seconds) * 1000
                + UInt64(clamping: timeout.components.attoseconds / 1_000_000_000_000_000)
            throw .syncPlay(.timeout(room: options.room, waitedMs: ms))
        }
    }

    private func handshake(_ connection: any WebSocketConnection) async -> Handshake {
        do throws(PlexError) {
            try await connection.send(text: SyncPlayFrames.hello(username: options.username, room: options.room))
            var welcomed = false
            while !Task.isCancelled {
                guard let frame = try await nextFrame(connection) else { continue }
                if case .hello = frame, !welcomed {
                    welcomed = true
                    // Plex clients announce their file, then ask for the roster, right after Hello.
                    if let sourceUri = options.sourceUri {
                        try await connection.send(text: SyncPlayFrames.file(sourceUri: sourceUri))
                    }
                    try await connection.send(text: SyncPlayFrames.list())
                }
                await receive(frame, on: connection)
                if welcomed, case .state = frame { return .joined }
            }
            return .timedOut
        } catch {
            return .failed(.syncPlay(.connectFailed(room: options.room, reason: error.description)))
        }
    }

    private func receiveLoop(_ connection: any WebSocketConnection, connectionID: UInt64) async {
        while !Task.isCancelled {
            do throws(PlexError) {
                if let frame = try await nextFrame(connection) { await receive(frame, on: connection) }
            } catch {
                await handleTransportDrop(connectionID: connectionID, connection: connection, reason: error.description)
                return
            }
        }
    }

    private func watchdogLoop(_ connection: any WebSocketConnection, connectionID: UInt64) async {
        while !Task.isCancelled {
            guard case let .open(_, activeID) = link, activeID == connectionID else { return }
            let currentMs = now()
            guard let deadlineMs = watchdog.nextDeadlineMs() else { return }
            if currentMs < deadlineMs {
                let waitMs = min(deadlineMs - currentMs, 60_000)
                try? await Task.sleep(for: .milliseconds(waitMs))
                continue
            }
            let action = await stepLiveness(connection, connectionID: connectionID)
            if action == .timedOut { return }
        }
    }

    /// Evaluates the liveness watchdog once at `now()` and performs any resulting action
    /// (a probe, or blackhole disconnect + unacknowledged-claim rollback). The probe is `List`
    /// on live Plex, which answers it with `List`, and JSON `Ping` on the emulator.
    @discardableResult
    public func pollLiveness() async -> SyncPlayLivenessWatchdog.Action {
        guard case let .open(connection, activeID) = link else { return .none }
        return await stepLiveness(connection, connectionID: activeID)
    }

    private func stepLiveness(
        _ connection: any WebSocketConnection,
        connectionID: UInt64
    ) async -> SyncPlayLivenessWatchdog.Action {
        guard case let .open(_, activeID) = link, activeID == connectionID else { return .none }
        let currentMs = now()
        let action = watchdog.poll(nowMs: currentMs)
        switch action {
        case .none:
            return .none
        case .sendPing:
            do throws(PlexError) {
                let probe = switch options.wire {
                case .live: try SyncPlayFrames.list()
                case .emulator: try SyncPlayFrames.ping(nowMs: currentMs)
                }
                try await connection.send(text: probe)
            } catch {
                await handleTransportDrop(connectionID: connectionID, connection: connection, reason: error.description)
            }
            return .sendPing
        case .timedOut:
            await handleTransportDrop(
                connectionID: connectionID,
                connection: connection,
                reason: "SyncPlay connection timed out after \(watchdog.totalTimeoutMs)ms without inbound frames"
            )
            return .timedOut
        }
    }

    private func handleTransportDrop(
        connectionID: UInt64,
        connection: any WebSocketConnection,
        reason: String
    ) async {
        guard case let .open(_, activeID) = link, activeID == connectionID else { return }
        link = .closed
        receiveTask?.cancel()
        receiveTask = nil
        watchdogTask?.cancel()
        watchdogTask = nil
        // Unacknowledged claims belong to the dropped socket; roll back to the last
        // server-confirmed state so replayed room state on reconnect is never rejected as stale.
        _ = machine.rollbackUnacknowledgedClaim()
        await connection.close()
        continuation.yield(.closed(reason: reason))
    }

    /// Reads one message; undecodable frames are reported and skipped rather than fatal.
    private func nextFrame(_ connection: any WebSocketConnection) async throws(PlexError) -> SyncPlayFrames.Inbound? {
        let text: String
        switch try await connection.receive() {
        case let .text(value): text = value
        case let .data(data): text = String(decoding: data, as: UTF8.self)
        }
        watchdog.recordInbound(nowMs: now())
        do throws(PlexError) {
            return try SyncPlayFrames.decode(text)
        } catch {
            continuation.yield(.protocolError(error.description))
            return nil
        }
    }

    /// Drops the socket and rejoins. Confirmed playback state is kept while any unacknowledged
    /// local claim rolls back so the server's replayed room state applies cleanly.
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
        let activeConnection: (any WebSocketConnection)?
        if case let .open(connection, _) = link {
            activeConnection = connection
        } else {
            activeConnection = nil
        }
        link = .closed
        generation += 1
        receiveTask?.cancel()
        receiveTask = nil
        watchdogTask?.cancel()
        watchdogTask = nil
        _ = machine.rollbackUnacknowledgedClaim()
        if let activeConnection {
            await activeConnection.close()
        }
    }

    // MARK: Inbound

    /// Arbiter event for a State frame, or `nil` when a counter-only frame carries nothing new.
    /// Live counter-only frames: a client counter acknowledges our own command, also when the
    /// server sends that change to everybody with its own counter; any other server counter means
    /// a peer changed playback; anything else is a heartbeat for the current state.
    static func remoteEvent(
        for state: SyncPlayFrames.State,
        machine: SyncplayMachine,
        username: String,
        nowMs: UInt64,
        localPositionMs: UInt64?,
        roomMs: UInt64? = nil
    ) -> SyncplayEvent? {
        let ours = state.clientAck > 0 && state.playstate.setBy == username
        let from: String?
        let commandID: UInt64
        if let explicit = state.commandId {
            (from, commandID) = (state.playstate.setBy, explicit)
        } else if state.serverAck > 0, !ours {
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
            positionMs: roomMs ?? state.positionMs,
            localPositionMs: localPositionMs
        )
    }

    private func receive(_ frame: SyncPlayFrames.Inbound, on connection: any WebSocketConnection) async {
        switch frame {
        case let .hello(hello):
            machine.joined(as: hello.username)
            continuation.yield(.welcome(username: hello.username))
        case let .state(state):
            latency.measure(state.ping, nowMs: now())
            // The room played on while a playing frame was on its way.
            let roomMs = state.positionMs + (state.playstate.paused ? 0 : UInt64(latency.forwardMs))
            let measured = await options.localPositionMs?()
            let isOurs = state.clientAck > 0 && state.playstate.setBy == machine.localDeviceID
            if machine.authority == .claimed, state.serverAck > 0, isOurs, state.clientAck < machine.commandID {
                // The server ignores us until it is acknowledged, so it has dropped every claim since
                // the one that comes back here. The acknowledgement carries the newest.
                machine.sendAgain(at: now())
                let answer = SyncPlayFrames.Acknowledging(server: state.serverAck, ping: latency.answer(state.ping))
                await reply(
                    try claimFrame(commandID: machine.commandID, paused: machine.paused, positionMs: machine.positionMs, doSeek: true, answer: answer),
                    on: connection
                )
            }
            // Answer every counter-only tick (and server changes) so the live server keeps us in sync.
            else if state.commandId == nil || state.serverAck > 0 {
                // A peer's change moves this player too, so its old position means nothing yet.
                let reported = machine.reportedPositionMs(
                    roomMs: roomMs, paused: state.playstate.paused, measuredMs: state.serverAck > 0 ? nil : measured
                )
                await reply(
                    try SyncPlayFrames.serverAck(state.serverAck, paused: state.playstate.paused, positionMs: reported, ping: latency.answer(state.ping), nowMs: now()),
                    on: connection
                )
            }
            if state.commandId.map({ $0 > 0 }) ?? (!state.playstate.paused || state.positionMs > 0) { authoritative = true }
            if state.serverAck == 0, state.clientAck != machine.commandID {
                machine.giveUpUnansweredClaim(at: now(), commandID: state.commandId)
            }
            guard let event = Self.remoteEvent(for: state, machine: machine, username: machine.localDeviceID, nowMs: now(), localPositionMs: measured, roomMs: roomMs) else {
                return
            }
            let outcome = machine.apply(event)
            publish(.playback(outcome, setBy: state.playstate.setBy))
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
            publish(.seats(seats))
        case let .list(rooms):
            let members = rooms[options.room] ?? [:]
            seatsByName = Dictionary(uniqueKeysWithValues: members.map { ($0.key, Seat(username: $0.key, isReady: $0.value.isReady)) })
            publish(.seats(seats))
        case let .error(payload):
            continuation.yield(.protocolError("Server rejected a frame: \(payload)"))
        case let .ping(value):
            // Live Plex never sends Ping and must never receive Pong; only the emulator is answered.
            guard options.wire == .emulator else { return }
            await reply(try SyncPlayFrames.pong(value), on: connection)
        case .pong:
            break
        }
    }

    /// Tells the app, and looks whether anybody has a picture now.
    private func publish(_ event: Event) {
        standstill = standstill.next(ready: seatsByName.values.map(\.isReady), room: machine, nowMs: now())
        continuation.yield(event)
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
        guard case let .open(connection, _) = link else { throw .syncPlay(.notConnected(room: options.room)) }
        try await connection.send(text: frame)
    }

    /// A claim in the dialect of this socket, which can acknowledge a server change too.
    private func claimFrame(
        commandID: UInt64, paused: Bool, positionMs: UInt64, doSeek: Bool, answer: SyncPlayFrames.Acknowledging? = nil
    ) throws(PlexError) -> String {
        switch options.wire {
        case .live:
            try SyncPlayFrames.liveState(clientCounter: commandID, paused: paused, positionMs: positionMs, doSeek: doSeek, nowMs: now(), answer: answer)
        case .emulator:
            try SyncPlayFrames.state(commandID: commandID, paused: paused, positionMs: positionMs, doSeek: doSeek, nowMs: now(), answer: answer)
        }
    }

    private func command(_ event: SyncplayEvent, doSeek: Bool) async throws(PlexError) {
        guard case let .open(connection, activeID) = link else {
            throw .syncPlay(.notConnected(room: options.room))
        }
        let outcome = machine.apply(event)
        publish(.playback(outcome, setBy: machine.localDeviceID))
        if case let .broadcast(commandID, paused, positionMs) = outcome.action {
            do throws(PlexError) {
                try await connection.send(text: claimFrame(commandID: commandID, paused: paused, positionMs: positionMs, doSeek: doSeek))
            } catch {
                if case let .open(_, currentID) = link, currentID == activeID {
                    _ = machine.rollbackUnacknowledgedClaim()
                }
                throw error
            }
        }
    }

    public func seek(to positionMs: UInt64) async throws(PlexError) {
        try await command(.localSeek(nowMs: now(), positionMs: positionMs), doSeek: true)
    }

    /// Play and pause keep the current position, so they never set `doSeek`.
    public func setPaused(_ paused: Bool, at positionMs: UInt64) async throws(PlexError) {
        let t = now()
        try await command(paused ? .localPause(nowMs: t, positionMs: positionMs) : .localPlay(nowMs: t, positionMs: positionMs), doSeek: false)
    }

    public func setReady(_ isReady: Bool) async throws(PlexError) {
        try await send(SyncPlayFrames.ready(isReady))
    }
}
