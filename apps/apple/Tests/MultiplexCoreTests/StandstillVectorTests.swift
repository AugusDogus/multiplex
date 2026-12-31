import Foundation
import Testing
@testable import MultiplexCore

/// `spec/conformance/standstill.vectors.json`: where a room goes in which nobody had a picture.
private struct StandstillVectors: Decodable {
    struct Times: Decodable { let standsMs: UInt64, movedMs: UInt64 }

    enum Step: Decodable {
        case room(nowMs: UInt64, paused: Bool, positionMs: UInt64)
        case seats(nowMs: UInt64, ready: [String: Bool?])
        case back(nowMs: UInt64, goesBackToMs: UInt64?)

        enum CodingKeys: String, CodingKey { case kind, nowMs, paused, positionMs, ready, goesBackToMs }

        init(from decoder: any Decoder) throws {
            let c = try decoder.container(keyedBy: CodingKeys.self)
            let nowMs = try c.decode(UInt64.self, forKey: .nowMs)
            switch try c.decode(String.self, forKey: .kind) {
            case "room":
                self = .room(nowMs: nowMs, paused: try c.decode(Bool.self, forKey: .paused), positionMs: try c.decode(UInt64.self, forKey: .positionMs))
            case "seats": self = .seats(nowMs: nowMs, ready: try c.decode([String: Bool?].self, forKey: .ready))
            case "back": self = .back(nowMs: nowMs, goesBackToMs: try c.decode(UInt64?.self, forKey: .goesBackToMs))
            case let kind: throw DecodingError.dataCorruptedError(forKey: .kind, in: c, debugDescription: "unknown kind \(kind)")
            }
        }
    }

    struct Vector: Decodable { let id: String, steps: [Step] }

    let times: Times
    let standstillVectors: [Vector]
}

@Suite("Shared cases of a room without a picture")
struct StandstillVectorTests {
    @Test func everyStandstillVectorPasses() throws {
        let spec: StandstillVectors = try Vectors.load("standstill.vectors.json")
        #expect(Standstill.standsMs == spec.times.standsMs && Standstill.movedMs == spec.times.movedMs)
        #expect(!spec.standstillVectors.isEmpty)
        for vector in spec.standstillVectors {
            var machine = SyncplayMachine(localDeviceID: "alice", lastUpdateMs: 0)
            var ready: [Bool?] = []
            var standstill = Standstill.someone
            for (index, step) in vector.steps.enumerated() {
                switch step {
                case let .room(nowMs, paused, positionMs):
                    // As the server says it: a newer command each time.
                    _ = machine.apply(.remoteState(
                        nowMs: nowMs, fromDeviceID: "bob", commandID: machine.commandID + 1, paused: paused, positionMs: positionMs, localPositionMs: nil
                    ))
                    standstill = standstill.next(ready: ready, room: machine, nowMs: nowMs)
                case let .seats(nowMs, seats):
                    ready = Array(seats.values)
                    standstill = standstill.next(ready: ready, room: machine, nowMs: nowMs)
                case let .back(nowMs, goesBackToMs):
                    #expect(standstill.goesBackTo(nowMs: nowMs) == goesBackToMs, "\(vector.id) step \(index + 1)")
                }
            }
        }
    }
}

@Suite("A seat whose server goes away")
struct RoomOutageTests {
    /// Looks every quarter of a second, as the app does, and returns what there was to do and when.
    private func look(_ outage: inout RoomOutage, from startMs: UInt64, to endMs: UInt64, hasPicture: Bool, isServerAway: Bool) -> [String] {
        stride(from: startMs, to: endMs, by: 250).compactMap { nowMs in
            let step = outage.look(hasPicture: hasPicture, isServerAway: isServerAway, nowMs: nowMs)
            return step == .nothing ? nil : "\(step) \(nowMs)"
        }
    }

    @Test func thePictureThatRunsOnMakesNoDifference() {
        var outage = RoomOutage()
        #expect(look(&outage, from: 0, to: 15_000, hasPicture: true, isServerAway: true).isEmpty)
        #expect(!outage.isStill && outage.mayBeReady)
    }

    @Test func itStandsUntilThePictureIsThereAndSaysReadyOnlyAfterThat() {
        var outage = RoomOutage()
        #expect(look(&outage, from: 0, to: 1_000, hasPicture: false, isServerAway: true) == ["stands 0"])
        #expect(outage.isStill && !outage.mayBeReady)
        // The server is back, and the picture is not.
        #expect(look(&outage, from: 1_000, to: 9_000, hasPicture: false, isServerAway: false).isEmpty)
        #expect(outage.isStill)
        #expect(look(&outage, from: 9_000, to: 10_000, hasPicture: true, isServerAway: false) == ["runs 9000"])
        // It follows the room again, but the room hears first where it goes.
        #expect(!outage.isStill && !outage.mayBeReady)
        outage.end()
        #expect(outage.mayBeReady)
    }

    @Test func aPictureThatStandsIsReasonToAskOnce() {
        var outage = RoomOutage()
        #expect(look(&outage, from: 0, to: 10_000, hasPicture: false, isServerAway: false) == ["asks 2000"])
        // The server is there: it only loads, and may say so as before.
        #expect(!outage.isStill && outage.mayBeReady)
        #expect(look(&outage, from: 10_000, to: 11_000, hasPicture: true, isServerAway: false).isEmpty)
        #expect(look(&outage, from: 11_000, to: 13_500, hasPicture: false, isServerAway: false) == ["asks 13000"])
        #expect(look(&outage, from: 13_500, to: 14_000, hasPicture: false, isServerAway: true) == ["stands 13500"])
    }
}

@Suite("A room in which nobody has a picture")
struct StandstillSessionTests {
    /// A room that plays from 1000 s, with alice, who is this seat, and bob in it.
    private func room(_ clock: TestClock) async throws -> (SyncPlaySession, FakeSocket) {
        let socket = FakeSocket(onSend: { frame in
            guard frame.contains("\"Hello\"") else { return [] }
            return [
                #"{"Hello":{"version":"1.6.4","username":"alice","room":{"name":"room-1"}}}"#,
                #"{"List":{"room-1":{"alice":{"position":0,"isReady":true},"bob":{"position":0,"isReady":true}}}}"#,
                #"{"State":{"playstate":{"paused":false,"position":1000,"setBy":"bob"},"ignoringOnTheFly":{"server":1}}}"#,
            ]
        })
        let session = SyncPlaySession(
            options: .init(url: builtIn("wss://syncplay.plex.tv/ws"), token: nil, room: "room-1", username: "alice", timeout: .seconds(5)),
            transport: socket, now: { clock.now() }
        )
        try await session.connect()
        // The list from the opening is one of the events that `hear` counts.
        for await event in session.events { if case .seats = event { break } }
        return (session, socket)
    }

    private func hear(_ frames: [String], _ socket: FakeSocket, _ session: SyncPlaySession) async {
        for frame in frames { await socket.deliver(frame) }
        // Frames keep their order: once this one is read, so are those before it.
        await socket.deliver(#"{"Set":{"user":{"nobody":{"event":{"left":true}}}}}"#)
        let count = frames.filter { $0.contains("\"Set\"") }.count + 1
        var seen = 0
        for await event in session.events {
            if case .seats = event { seen += 1 }
            if seen == count { break }
        }
    }

    private func ready(_ name: String, _ isReady: Bool) -> String { #"{"Set":{"ready":{"username":"\#(name)","isReady":\#(isReady)}}}"# }
    private func tick(_ seconds: Int) -> String { #"{"State":{"playstate":{"paused":false,"position":\#(seconds),"setBy":"bob"}}}"# }

    @Test func itGoesBackToWhereTheLastPictureStoodAndOnlyOnce() async throws {
        let clock = TestClock(0)
        let (session, socket) = try await room(clock)
        await hear([], socket, session)
        clock.advance(by: 5_000)
        await hear([ready("alice", false)], socket, session)
        clock.advance(by: 2_000)
        await hear([ready("bob", false)], socket, session)
        for second in stride(from: 1_008, through: 1_180, by: 1) {
            clock.advance(by: 1_000)
            await hear([tick(second)], socket, session)
        }
        let back = await session.goesBackTo()
        #expect(back == 1_007_000)
        try await session.seek(to: #require(back))
        let sent = try #require(await socket.sent.last)
        #expect(sent.contains(#""doSeek":true"#) && sent.contains("1007"))
        // The room has moved, and with it whatever anybody would take it back to.
        #expect(await session.goesBackTo() == nil)
        await session.close()
    }

    @Test func somebodyWithAPictureIsJoined() async throws {
        let clock = TestClock(0)
        let (session, socket) = try await room(clock)
        await hear([ready("alice", false)], socket, session)
        clock.advance(by: 60_000)
        await hear([tick(1_060)], socket, session)
        #expect(await session.goesBackTo() == nil)
        await session.close()
    }
}
