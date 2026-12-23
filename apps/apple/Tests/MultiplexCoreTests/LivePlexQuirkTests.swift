import Foundation
import Testing
@testable import MultiplexCore

/// Behavior only a real Plex server showed.
@Suite struct LivePlexQuirkTests {
    @Test func aFrameIsAsOldAsHalfTheRoundTripPlusWhatTheServerDoesNotSee() {
        let ping: [String: JSONValue] = ["clientLatencyCalculation": .integer(10), "serverRtt": .number(0.1)]
        func measured(_ now: UInt64, _ ping: [String: JSONValue]?) -> Latency {
            var latency = Latency()
            latency.measure(ping, nowMs: now)
            return latency
        }
        let even = measured(10_100, ping)
        #expect(abs(even.forwardMs - 50) < 0.001)
        #expect(abs(measured(10_200, ping).forwardMs - 200) < 0.001)
        #expect(even.answer(ping)?["clientRtt"] == .number(0.1))
        #expect(measured(9_000, ping) == Latency())
        #expect(measured(10_100, nil) == Latency())
    }

    @Test func aRoomEveryoneElseLeftIsAbandonedForItsGuestsOnly() throws {
        func room(createdBy: String, users: String) throws -> Room {
            try JSONDecoder().decode(Room.self, from: Data(#"{"id":"r","title":"t",\#(createdBy)"users":[\#(users)]}"#.utf8))
        }
        let me = #"{"id":2,"title":"me"}"#, host = #"{"id":1,"title":"host"}"#
        #expect(try room(createdBy: #""createdBy":1,"#, users: me).isAbandoned(for: 2))
        #expect(try !room(createdBy: #""createdBy":1,"#, users: "\(host),\(me)").isAbandoned(for: 2))
        #expect(try !room(createdBy: #""createdBy":2,"#, users: me).isAbandoned(for: 2))
        #expect(try !room(createdBy: "", users: me).isAbandoned(for: 2))
    }

    @Test func aTrackPlexHasNotNumberedYetNeverCostsTheItem() throws {
        let json = #"{"key":"/p","Stream":[{"streamType":3,"codec":"eia_608","embeddedInVideo":"1"},{"id":7,"streamType":2,"codec":"aac"}]}"#
        #expect(try JSONDecoder().decode(MediaPart.self, from: Data(json.utf8)).streams?.map(\.id) == [7])
    }

    @Test func heartbeatsAreAnsweredWithWhereThePlayerIsUnlessItIsFarOff() {
        let machine = SyncplayMachine(localDeviceID: "mine", commandID: 1, paused: false, positionMs: 0, lastUpdateMs: 0)
        #expect(machine.reportedPositionMs(roomMs: 10_000, paused: false, measuredMs: 9_880) == 9_880)
        #expect(machine.reportedPositionMs(roomMs: 10_000, paused: false, measuredMs: 0) == 10_000)
        #expect(machine.reportedPositionMs(roomMs: 10_000, paused: true, measuredMs: 9_880) == 10_000)
        #expect(machine.reportedPositionMs(roomMs: 10_000, paused: false, measuredMs: nil) == 10_000)
    }
}
