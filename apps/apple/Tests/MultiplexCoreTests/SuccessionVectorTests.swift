import Foundation
import Testing
@testable import MultiplexCore

/// `spec/conformance/succession.vectors.json`: in which room people go on to the next episode, who makes
/// and starts it, and when.
struct SuccessionVectors: Decodable {
    struct Listed: Decodable {
        let id: String
        let createdBy: Int?
        let startsAt: Int?
        let sourceUri: String
        let users: [Int]

        var room: Room { SuccessionVectors.room(id, createdBy: createdBy, startsAt: startsAt, sourceUri: sourceUri, users: users) }
    }

    struct ReadySeat: Decodable {
        let name: String
        let isReady: Bool?
        var seat: Seat { Seat(username: name, isReady: isReady) }
    }

    struct SeatCase: Decodable { let id: String, seat: String, goesOn: Bool, account: Int? }
    struct TurnCase: Decodable { let id: String, seats: [String], hostId: Int?, order: [String] }
    struct NextRoomCase: Decodable { let id: String, ownId: Int, current: Listed, sourceUri: String, rooms: [Listed], first: String?, twins: [String] }
    struct CompleteCase: Decodable { let id: String, own: String, seats: [ReadySeat], awaited: [String], isComplete: Bool }

    struct Made: Decodable, Equatable { let atMs: UInt64, users: [Int] }
    struct Outcome: Decodable, Equatable { let looksAtMs: [UInt64], makes: [Made], takes: String, leaves: [String], doneAtMs: UInt64 }
    struct OpenCase: Decodable {
        struct Appears: Decodable { let atMs: UInt64, room: Listed }
        let id: String, own: String, seats: [String], hostId: Int, members: [Int], friends: [Int]
        let refusesOthers: Bool, why: GoOn, listed: [Appears], expect: Outcome
    }

    struct StartCase: Decodable {
        struct Event: Decodable { let atMs: UInt64, seats: [ReadySeat]?, hasStarted: Bool? }
        let id: String, own: String, hostId: Int, awaited: [String], events: [Event], startsAtMs: UInt64?
    }

    let times: NextRoomTimes
    let seatVectors: [SeatCase]
    let turnVectors: [TurnCase]
    let nextRoomVectors: [NextRoomCase]
    let completeVectors: [CompleteCase]
    let openVectors: [OpenCase]
    let startVectors: [StartCase]

    static func load() throws -> SuccessionVectors {
        let url = ParityContract.repoRoot.appendingPathComponent("spec/conformance/succession.vectors.json")
        return try JSONDecoder().decode(SuccessionVectors.self, from: Data(contentsOf: url))
    }

    static func room(_ id: String, createdBy: Int?, startsAt: Int?, sourceUri: String?, users: [Int]) -> Room {
        var room = Room(id: id, title: "An episode", type: nil, sourceUri: sourceUri, syncplayHost: nil, syncplayPort: nil, users: users.map { RoomUser(id: $0, title: "Viewer \($0)") })
        room.createdBy = createdBy
        room.startsAt = startsAt
        return room
    }
}

/// A clock that only moves when somebody waits.
private actor TestTime {
    private(set) var nowMs: UInt64 = 0
    func pass(_ ms: Int) { nowMs += UInt64(ms) }
    nonisolated var clock: RoomClock { RoomClock(nowMs: { await self.nowMs }, sleep: { await self.pass($0) }) }
}

/// Plex as an open case has it. Requests take no time.
private actor VectorRooms: RoomService {
    nonisolated let userID: Int
    private let vector: SuccessionVectors.OpenCase
    private let current: Room
    private let time: TestTime
    private(set) var looks: [UInt64] = []
    private(set) var makes: [SuccessionVectors.Made] = []
    private(set) var leaves: [String] = []
    private var mine: Room?

    init(_ vector: SuccessionVectors.OpenCase, current: Room, time: TestTime) throws {
        self.vector = vector
        self.current = current
        self.time = time
        userID = try #require(SeatName.account(vector.own))
    }

    func list() async throws(PlexError) -> [Room] {
        let nowMs = await time.nowMs
        looks.append(nowMs)
        return vector.listed.filter { $0.atMs <= nowMs }.map(\.room.room) + [mine].compactMap(\.self)
    }

    func get(_ id: String) async throws(PlexError) -> Room { current }

    func create(title: String, source: SourceURI, invite: [Int]) async throws(PlexError) -> Room {
        makes.append(.init(atMs: await time.nowMs, users: invite))
        if vector.refusesOthers, !invite.allSatisfy(vector.friends.contains) { throw .httpStatus(operation: "Create", url: "", status: 403) }
        let made = SuccessionVectors.room("mine", createdBy: userID, startsAt: 1_000, sourceUri: source.rawValue, users: [userID] + invite)
        mine = made
        return made
    }

    func leave(_ id: String) async throws(PlexError) { leaves.append(id) }
    func friends() async throws(PlexError) -> [Int] { vector.friends }
}

@Suite("Going on to the next episode")
struct SuccessionVectorTests {
    private let source = SourceURI(machineIdentifier: "pms", key: "/library/metadata/204")

    private func current(host: Int, users: [Int] = []) -> Room {
        SuccessionVectors.room("now", createdBy: host, startsAt: 900, sourceUri: nil, users: users)
    }

    @Test func theTimesAreTheSharedOnes() throws {
        #expect(try SuccessionVectors.load().times == NextRoomTimes())
    }

    @Test func whichSeatsGoOnByThemselves() throws {
        let cases = try SuccessionVectors.load().seatVectors
        #expect(!cases.isEmpty)
        for vector in cases {
            #expect(SeatName.goesOn(vector.seat) == vector.goesOn, "\(vector.id)")
            #expect(SeatName.account(vector.seat) == vector.account, "\(vector.id)")
        }
    }

    @Test func whoseTurnItIs() throws {
        let cases = try SuccessionVectors.load().turnVectors
        #expect(!cases.isEmpty)
        for vector in cases {
            for names in [vector.seats, vector.seats.reversed()] {
                #expect(vector.order.map { Succession.turn(names, own: $0, host: vector.hostId) } == Array(vector.order.indices), "\(vector.id)")
            }
            #expect(Set(vector.seats.filter(SeatName.goesOn)) == Set(vector.order), "\(vector.id): nobody else has a turn")
        }
    }

    @Test func whichRoomIsTheNextOne() throws {
        let cases = try SuccessionVectors.load().nextRoomVectors
        #expect(!cases.isEmpty)
        for vector in cases {
            let wanted = try #require(SourceURI(parsing: vector.sourceUri))
            let found = Succession.find(in: vector.rooms.map(\.room), after: vector.current.room, source: wanted, own: vector.ownId)
            #expect(found.first?.id == vector.first, "\(vector.id)")
            #expect(found.twins.map(\.id) == vector.twins, "\(vector.id)")
        }
    }

    @Test func whenEverybodyIsThere() throws {
        let cases = try SuccessionVectors.load().completeVectors
        #expect(!cases.isEmpty)
        for vector in cases {
            #expect(Succession.isComplete(vector.seats.map(\.seat), own: vector.own, awaited: vector.awaited) == vector.isComplete, "\(vector.id)")
        }
    }

    @Test func whoMakesTheRoomAndWhen() async throws {
        let cases = try SuccessionVectors.load().openVectors
        #expect(!cases.isEmpty)
        for vector in cases {
            let time = TestTime()
            let room = current(host: vector.hostId, users: vector.members)
            let rooms = try VectorRooms(vector, current: room, time: time)
            let opened = try await NextRoom(rooms: rooms, clock: time.clock)
                .open(from: .init(room: room, names: vector.seats, own: vector.own), title: "The next one", source: source, why: vector.why)
            let outcome = SuccessionVectors.Outcome(
                looksAtMs: await rooms.looks, makes: await rooms.makes, takes: opened?.room.id ?? "none", leaves: await rooms.leaves, doneAtMs: await time.nowMs
            )
            #expect(outcome == vector.expect, "\(vector.id)")
        }
    }

    @Test func whoStartsTheRoomAndWhen() async throws {
        let cases = try SuccessionVectors.load().startVectors
        #expect(!cases.isEmpty)
        for vector in cases {
            let time = TestTime()
            let starts = await NextRoom.awaitStart(of: current(host: vector.hostId), awaited: vector.awaited, clock: time.clock) {
                let nowMs = await time.nowMs
                let past = vector.events.filter { $0.atMs <= nowMs }
                let seats = past.last { $0.seats != nil }?.seats ?? []
                return NextRoom.Sight(own: vector.own, seats: seats.map(\.seat), hasStarted: past.contains { $0.hasStarted == true })
            }
            #expect(await (starts ? time.nowMs : nil) == vector.startsAtMs, "\(vector.id)")
        }
    }
}
