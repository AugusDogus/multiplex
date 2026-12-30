import Foundation

/// How long seats wait for each other when a room goes on, in milliseconds. The same in every app.
public struct NextRoomTimes: Sendable, Equatable, Decodable {
    /// Between two looks at the list of rooms.
    public var lookMs = 1_500
    /// How long each seat gives the one before it to make the room, which takes Plex half a second.
    public var turnMs = 2_500
    /// How long a room that another seat makes at the same moment can take to be listed.
    public var settleMs = 1_000
    /// How long the first one ready waits for others to come, who may stay behind on purpose.
    public var comeMs = 2_500
    /// How long it then waits for those who came to load.
    public var graceMs = 5_000
    /// How long each seat gives the one before it to start the room.
    public var startMs = 2_000

    public init() {}
}

/// Why this seat goes on: the viewer pressed Play Now, or the episode is over.
public enum GoOn: String, Sendable, Decodable { case asked = "Asked", due = "Due" }

/// What going on asks of Plex, for the signed-in account.
public protocol RoomService: Sendable {
    var userID: Int { get }
    func list() async throws(PlexError) -> [Room]
    func get(_ id: String) async throws(PlexError) -> Room
    func create(title: String, source: SourceURI, invite: [Int]) async throws(PlexError) -> Room
    func leave(_ id: String) async throws(PlexError)
    /// The accounts of this viewer's friends.
    func friends() async throws(PlexError) -> [Int]
}

/// Watch Together as the account of `session` sees it.
public struct AccountRooms: RoomService {
    let context: PlexContext
    let session: PlexSession

    public init(context: PlexContext, session: PlexSession) {
        self.context = context
        self.session = session
    }

    public var userID: Int { session.user.id }
    public func list() async throws(PlexError) -> [Room] { try await Together.list(context, session: session) }
    public func get(_ id: String) async throws(PlexError) -> Room { try await Together.get(context, session: session, id: id) }
    public func create(title: String, source: SourceURI, invite: [Int]) async throws(PlexError) -> Room {
        try await Together.create(context, session: session, title: title, source: source, invite: invite)
    }
    public func leave(_ id: String) async throws(PlexError) { try await Together.leave(context, session: session, id: id) }
    public func friends() async throws(PlexError) -> [Int] { try await FriendsClient.list(context, token: session.token).map(\.id) }
}

/// The time that seats wait by, so that tests need not wait.
public struct RoomClock: Sendable {
    public let nowMs: @Sendable () async -> UInt64
    /// Returns early when the task is cancelled.
    public let sleep: @Sendable (_ ms: Int) async -> Void

    public init(nowMs: @escaping @Sendable () async -> UInt64, sleep: @escaping @Sendable (Int) async -> Void) {
        self.nowMs = nowMs
        self.sleep = sleep
    }

    public static let live = RoomClock(nowMs: { SyncPlaySession.wallClockMs() }, sleep: { try? await Task.sleep(for: .milliseconds($0)) })
}

/// The room for the next episode: finding or making it, and starting it once the others are there.
public struct NextRoom: Sendable {
    /// The seat a viewer goes on from: the room, everybody's name in it, and the viewer's own.
    public struct Seated: Sendable {
        public let room: Room
        public let names: [String]
        public let own: String

        public init(room: Room, names: [String], own: String) {
            self.room = room
            self.names = names
            self.own = own
        }
    }

    public struct Opened: Sendable, Equatable {
        public let room: Room
        /// Who was in the room before, and could not be invited to this one.
        public var leftOut: [String] = []
    }

    let rooms: any RoomService
    let times: NextRoomTimes
    let clock: RoomClock

    public init(rooms: any RoomService, times: NextRoomTimes = NextRoomTimes(), clock: RoomClock = .live) {
        self.rooms = rooms
        self.times = times
        self.clock = clock
    }

    /// The room that somebody has made for `source`, if there is one. Leaves those made twice.
    public func look(from room: Room, for source: SourceURI) async throws(PlexError) -> Room? {
        let found = Succession.find(in: try await rooms.list(), after: room, source: source, own: rooms.userID)
        // Plex ends a room nobody is in any more. If this fails, it only stays in a list.
        for twin in found.twins { try? await rooms.leave(twin.id) }
        return found.first
    }

    /// The room for the episode `title` at `source`. Made here when it is this seat's turn, or at once when
    /// the viewer asked for it; otherwise the seat before this one makes it. `nil` when the task is cancelled.
    public func open(from: Seated, title: String, source: SourceURI, why: GoOn) async throws(PlexError) -> Opened? {
        let others = Succession.others(from.names, own: from.own).count
        let turn = why == .asked ? 0 : Succession.turn(from.names, own: from.own, host: from.room.hostID)

        var found = await look(for: source, from: from.room, turns: turn)
        guard !Task.isCancelled else { return nil }
        // The last look also finds the room of an earlier try whose answer got lost.
        if found == nil { found = try await look(from: from.room, for: source) }
        if let found { return Opened(room: others > 1 ? await settled(found, from: from.room, source: source) : found) }
        guard !Task.isCancelled else { return nil }

        // Friends may have been invited since this seat opened the room, and others have left it.
        let current = (try? await rooms.get(from.room.id)) ?? from.room
        let members = current.users.filter { $0.id != rooms.userID }
        func create(_ users: [RoomUser]) async throws(PlexError) -> Opened {
            var room = try await rooms.create(title: title, source: source, invite: users.map(\.id))
            if others > 0 { room = await settled(room, from: from.room, source: source) }
            return Opened(room: room, leftOut: members.filter { user in !room.users.contains { $0.id == user.id } }.map(\.title))
        }

        do throws(PlexError) {
            return try await create(members)
        } catch {
            guard Self.isRefusal(error) else { throw error }
            // Not everybody here has to be a friend of this viewer's. Another seat may be allowed to.
            if let theirs = await look(for: source, from: from.room, turns: others) { return Opened(room: theirs) }
            guard !Task.isCancelled else { return nil }
            guard let friends = try? await rooms.friends() else { throw error }
            return try await create(members.filter { friends.contains($0.id) })
        }
    }

    /// Looks for as long as `turns` last. A look that fails is made up for by the next one.
    private func look(for source: SourceURI, from room: Room, turns: Int) async -> Room? {
        var leftMs = turns * times.turnMs
        while leftMs > 0, !Task.isCancelled {
            if let found = try? await look(from: room, for: source) { return found }
            await clock.sleep(min(leftMs, times.lookMs))
            leftMs -= times.lookMs
        }
        return nil
    }

    /// `found`, or the one that another seat made at the same moment and everybody takes.
    private func settled(_ found: Room, from room: Room, source: SourceURI) async -> Room {
        await clock.sleep(times.settleMs)
        return (try? await look(from: room, for: source)) ?? found
    }

    /// Plex understood, and said no to what was asked, not to this sign-in or to so many requests.
    private static func isRefusal(_ error: PlexError) -> Bool {
        guard case let .httpStatus(_, _, status) = error else { return false }
        return (400..<500).contains(status) && status != 401 && status != 429
    }

    /// What a seat sees of the room it has come to.
    public struct Sight: Sendable {
        public let own: String
        public let seats: [Seat]
        public let hasStarted: Bool

        public init(own: String, seats: [Seat], hasStarted: Bool) {
            self.own = own
            self.seats = seats
            self.hasStarted = hasStarted
        }
    }

    /// How often a waiting seat looks at its room.
    private static let glanceMs = 100

    /// Waits until it is this seat's turn to start `room`: once this player can play, and those `awaited` can
    /// too or have had their time. One seat starts it, and the next one if it did not. `false` when the room
    /// plays already, or the task is cancelled.
    public static func awaitStart(
        of room: Room, awaited: [String], times: NextRoomTimes = NextRoomTimes(), clock: RoomClock = .live,
        sight: @Sendable () async -> Sight
    ) async -> Bool {
        /// Returns once `holds`, or the room plays, or `ms` are over.
        func wait(atMostMs ms: Int?, until holds: (Sight) -> Bool) async {
            let begunMs = await clock.nowMs()
            while !Task.isCancelled {
                let now = await sight()
                if now.hasStarted || holds(now) { return }
                var pauseMs = glanceMs
                if let ms {
                    let goneMs = await clock.nowMs()
                    let leftMs = ms - Int(goneMs - min(begunMs, goneMs))
                    if leftMs <= 0 { return }
                    pauseMs = min(pauseMs, leftMs)
                }
                await clock.sleep(pauseMs)
            }
        }
        await wait(atMostMs: nil) { seen in seen.seats.contains { $0.username == seen.own && $0.isReady == true } }
        await wait(atMostMs: times.comeMs) { Succession.isComplete($0.seats, own: $0.own, awaited: awaited) }
        await wait(atMostMs: times.graceMs) { Succession.isComplete($0.seats, own: $0.own, awaited: []) }
        let seen = await sight()
        let turn = Succession.turn(seen.seats.map(\.username), own: seen.own, host: room.hostID)
        if turn > 0 { await wait(atMostMs: turn * times.startMs) { _ in false } }
        let hasStarted = await sight().hasStarted
        return !Task.isCancelled && !hasStarted
    }
}
