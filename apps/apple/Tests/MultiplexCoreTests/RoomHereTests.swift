import Foundation
import Testing
@testable import MultiplexCore

@MainActor struct RoomHereTests {
    /// Plex as far as making and leaving a room goes.
    private actor Rooms: RoomService {
        nonisolated let userID = 1
        private(set) var asked: [String] = []
        private let refuses: Bool

        init(refuses: Bool = false) { self.refuses = refuses }

        private static func room(_ title: String) -> Room {
            Room(id: "room-1", title: title, type: nil, sourceUri: nil, syncplayHost: nil, syncplayPort: nil, users: [])
        }

        func create(title: String, source: SourceURI, invite: [Int]) async throws(PlexError) -> Room {
            asked.append("create \(title) for \(invite)")
            if refuses { throw .cancelled(operation: "Create Watch Together room") }
            return Self.room(title)
        }

        func leave(_ id: String) async throws(PlexError) { asked.append("leave \(id)") }
        func list() async throws(PlexError) -> [Room] { [] }
        func get(_ id: String) async throws(PlexError) -> Room { Self.room(id) }
        func friends() async throws(PlexError) -> [Int] { [] }
    }

    private func seat(welcomes: Bool = true) -> SyncPlaySession {
        let socket = FakeSocket(onSend: { frame in
            guard welcomes, frame.contains("\"Hello\"") else { return [] }
            return [
                #"{"Hello":{"version":"1.6.4","username":"augie","room":{"name":"room-1"}}}"#,
                #"{"State":{"commandId":0,"playstate":{"paused":true,"position":0,"setBy":null}}}"#,
            ]
        })
        return SyncPlaySession(
            options: .init(url: builtIn("ws://127.0.0.1:32401/syncplay"), token: nil, room: "room-1", username: "augie", timeout: .milliseconds(200)),
            transport: socket, now: { 10_000 }
        )
    }

    private func open(_ rooms: Rooms, welcomes: Bool = true, place: RoomHere.Place?) async throws(PlexError) -> RoomHere.Opened? {
        try await RoomHere.open(
            in: rooms, title: "Heat", source: SourceURI(machineIdentifier: "pms", key: "/library/metadata/1"), invite: [2, 3],
            takeSeat: { _ in seat(welcomes: welcomes) }, place: { place }
        )
    }

    @Test(arguments: [true, false]) func theRoomHearsWhereThePlayerIs(isPaused: Bool) async throws {
        let rooms = Rooms()
        let opened = try #require(try await open(rooms, place: .init(isPaused: isPaused, positionMs: 300_000)))
        let machine = await opened.seat.machine
        #expect(machine.paused == isPaused && machine.positionMs == 300_000)
        #expect(await opened.seat.hasAuthoritativeState)
        #expect(await rooms.asked == ["create Heat for [2, 3]"])
        await opened.seat.close()

        // The player follows the room only from here on, but the room's first word, "paused at 0", still waits in line.
        var news = RoomHere.News(), all = 0, followed: [SyncplayAction] = []
        for await event in opened.seat.events {
            guard case let .playback(outcome, _) = event else { continue }
            all += 1
            if news.isCurrent(event) { followed.append(outcome.action) }
            if case .broadcast = outcome.action { break }
        }
        #expect(all == 2)
        #expect(followed.count == 1)
    }

    @Test func noRoomIsLeftBehindByOneThatFailedOrThatNobodyIsThereFor() async throws {
        let place = RoomHere.Place(isPaused: false, positionMs: 1)
        let refusing = Rooms(refuses: true)
        await #expect(throws: PlexError.self) { _ = try await open(refusing, place: place) }
        #expect(await refusing.asked == ["create Heat for [2, 3]"])
        let silent = Rooms()
        await #expect(throws: PlexError.self) { _ = try await open(silent, welcomes: false, place: place) }
        #expect(await silent.asked.last == "leave room-1")
        let closed = Rooms()
        #expect(try await open(closed, place: nil) == nil, "the viewer has closed the player")
        #expect(await closed.asked.last == "leave room-1")
    }
}
