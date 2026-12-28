import Foundation
import Testing
@testable import MultiplexCore

/// `spec/conformance/room.vectors.json`: what the server sends, what this client must answer, and
/// where that leaves the room.
struct RoomVectors: Decodable {
    struct SilentLink: Decodable { let probeAfterMs: UInt64 }

    struct Answer: Decodable {
        let server: UInt64
        let paused: Bool
        let positionMs: Double
        let clientRttMs: Double?
    }

    struct Room: Decodable {
        let commandId: UInt64
        let authority: String
        let paused: Bool
        let positionMs: UInt64
    }

    struct Step: Decodable {
        let kind: String
        let nowMs: UInt64
        let playerMs: UInt64?
        let positionMs: UInt64?
        let frame: JSONValue?
        let answer: Answer?
        let room: Room
    }

    struct Vector: Decodable {
        let id: String
        let steps: [Step]
    }

    let silentLink: SilentLink
    let roomVectors: [Vector]
}

@Suite("Shared room cases")
struct RoomVectorTests {
    let spec: RoomVectors

    init() throws {
        spec = try Vectors.load("room.vectors.json")
    }

    @Test func aSilentLinkIsProbedWhenTheSharedRuleSaysSo() {
        #expect(SyncPlayLivenessConfig.standard.idlePingMs == spec.silentLink.probeAfterMs)
    }

    @Test func everyRoomVectorPasses() async throws {
        #expect(!spec.roomVectors.isEmpty)
        for vector in spec.roomVectors {
            try await play(vector)
        }
    }

    private func play(_ vector: RoomVectors.Vector) async throws {
        let first = try #require(vector.steps.first)
        let clock = TestClock(first.nowMs)
        let player = TestPositionBox(first.playerMs)
        let opening = try Self.text(first)
        let socket = FakeSocket(onSend: { frame in
            frame.contains("\"Hello\"")
                ? [#"{"Hello":{"version":"1.6.4","username":"alice","room":{"name":"room-1"}}}"#, opening]
                : []
        })
        let session = SyncPlaySession(
            options: .init(
                url: builtIn("wss://syncplay.plex.tv/ws"), token: nil, room: "room-1", username: "alice",
                timeout: .seconds(5), localPositionMs: { player.get() }
            ),
            transport: socket,
            now: { clock.now() }
        )
        try await session.connect()
        for (index, step) in vector.steps.enumerated() {
            let at = "\(vector.id) step \(index + 1)"
            clock.advance(by: step.nowMs - clock.now())
            switch step.kind {
            case "server_state":
                if index > 0 {
                    player.set(step.playerMs)
                    await socket.deliver(try Self.text(step))
                    // Frames keep their order: once this one is read, the State before it is answered.
                    await socket.deliver(#"{"Set":{"ready":{"username":"bob","isReady":true}}}"#)
                    for await event in session.events { if case .seats = event { break } }
                }
                try Self.check(await socket.sent.last, step.answer, at)
            case "local_seek":
                try await session.seek(to: try #require(step.positionMs))
            case "socket_lost":
                await socket.close()
                for await event in session.events { if case .closed = event { break } }
            default:
                Issue.record("\(at): unknown kind \(step.kind)")
            }
            let machine = await session.machine
            #expect(machine.commandID == step.room.commandId, "\(at)")
            #expect((machine.authority == .claimed ? "claimed" : "confirmed") == step.room.authority, "\(at)")
            #expect(machine.paused == step.room.paused, "\(at)")
            #expect(abs(Double(machine.positionMs) - Double(step.room.positionMs)) <= 1, "\(at): \(machine.positionMs)")
        }
        await session.close()
    }

    private static func text(_ step: RoomVectors.Step) throws -> String {
        String(decoding: try JSONEncoder().encode(try #require(step.frame)), as: UTF8.self)
    }

    private static func check(_ sent: String?, _ expected: RoomVectors.Answer?, _ at: String) throws {
        let expected = try #require(expected, "\(at)")
        guard case let .state(state) = try SyncPlayFrames.decode(try #require(sent, "\(at)")) else {
            Issue.record("\(at): not answered")
            return
        }
        #expect(abs(state.playstate.position * 1000 - expected.positionMs) <= 1, "\(at): \(state.playstate.position)")
        #expect(state.playstate.paused == expected.paused, "\(at)")
        #expect(state.serverAck == expected.server && state.ignoringOnTheFly?.client == 0, "\(at)")
        let trip: Double? = switch state.ping?["clientRtt"] {
        case let .number(value): value * 1000
        case let .integer(value): Double(value) * 1000
        default: nil
        }
        if let wanted = expected.clientRttMs {
            #expect(abs((trip ?? -1) - wanted) <= 1, "\(at): clientRtt \(String(describing: trip))")
        } else {
            #expect(trip == nil, "\(at)")
        }
    }
}
