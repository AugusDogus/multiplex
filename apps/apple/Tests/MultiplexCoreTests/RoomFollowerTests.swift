import MultiplexCore
import Testing

/// Keeping a player whose jumps take time with a playing room.
@Suite("Room follower")
struct RoomFollowerTests {
    /// A seat in a room that ticks once a second. Its player takes the next of `loadMs` for every jump,
    /// over and over, or `decodeMs` when the place is buffered.
    private struct Seat {
        var follower = RoomFollower()
        var room = SyncplayMachine(localDeviceID: "me", commandID: 0, paused: true, positionMs: 0, lastUpdateMs: 0)
        let loadMs: [UInt64]
        var decodesAfterLoading = false
        var decodeMs: @Sendable (UInt64) -> UInt64 = { _ in 100 }
        /// When the data of a jump out of the buffer is there.
        var loadsAtMs: UInt64 = 0
        /// How much comes with it.
        var chunkMs: UInt64 = 2_000
        /// How many times as fast as it plays the buffer fills.
        var fill = 3.0
        /// With this its buffer grows by whole segments instead, each taking that long.
        var segmentMs: UInt64?

        var nowMs: UInt64 = 0
        var position = 0.0
        var isPaused = true
        var isHeld = false
        var rate = 1.0
        var landsAtMs: UInt64?
        var buffer: ClosedRange<UInt64> = 0...30_000

        var jumps: [UInt64] = []
        var rates: [Double] = []
        var loads = 0
        var heldMs: UInt64 = 0
        var pauses = 0

        init(_ loadMs: UInt64...) { self.loadMs = loadMs }

        var reading: PlayerReading {
            PlayerReading(positionMs: UInt64(position), durationMs: 7_200_000, isLoading: landsAtMs != nil, isPaused: isPaused, bufferedMs: [buffer])
        }
        var offMs: Int64 { Int64(position) - Int64(room.projectedPositionMs(at: nowMs)) }

        mutating func carryOut(_ moves: [PlayerMove]) {
            for move in moves {
                switch move {
                case let .seek(toMs):
                    if buffer.contains(toMs) {
                        landsAtMs = nowMs + decodeMs(toMs)
                    } else {
                        loadsAtMs = nowMs + loadMs[loads % loadMs.count]
                        landsAtMs = loadsAtMs + (decodesAfterLoading ? decodeMs(toMs) : 0)
                        loads += 1
                        buffer = toMs...toMs
                    }
                    position = Double(toMs)
                    jumps.append(toMs)
                case .play: isPaused = false
                case .pause: isPaused = true; isHeld = false; pauses += 1
                case let .rate(next): rate = next; rates.append(next)
                case let .hold(held): isHeld = held
                }
            }
        }

        mutating func hear(_ commandID: UInt64? = nil, paused: Bool? = nil, positionMs: UInt64? = nil) {
            let outcome = room.apply(.remoteState(
                nowMs: nowMs, fromDeviceID: "host", commandID: commandID ?? room.commandID, paused: paused ?? room.paused,
                positionMs: positionMs ?? room.projectedPositionMs(at: nowMs), localPositionMs: landsAtMs == nil ? UInt64(position) : nil
            ))
            carryOut(follower.follow(outcome, player: reading, nowMs: nowMs))
        }

        mutating func pass(_ ms: UInt64) {
            for _ in 0..<ms / 10 {
                nowMs += 10
                if let lands = landsAtMs {
                    if nowMs >= loadsAtMs { buffer = buffer.lowerBound...max(buffer.upperBound, buffer.lowerBound + chunkMs) }
                    if nowMs >= lands { landsAtMs = nil }
                } else {
                    if isHeld { heldMs += 10 } else if !isPaused { position += 10 * rate }
                    let grown = segmentMs.map { nowMs % $0 == 0 ? 6_000 : 0 } ?? UInt64(10 * fill)
                    buffer = buffer.lowerBound...max(buffer.upperBound + grown, UInt64(position))
                }
                carryOut(follower.settle(reading, nowMs: nowMs))
                if nowMs % 1_000 == 0 { hear() }
            }
        }

        /// Another seat sends the room to `positionMs`, and it plays on for a while.
        mutating func go(to positionMs: UInt64, for ms: UInt64 = 20_000) -> [UInt64] {
            jumps = []
            heldMs = 0
            hear(room.commandID + 1, paused: false, positionMs: positionMs)
            pass(ms)
            return jumps
        }

        mutating func start() {
            hear(1, paused: false, positionMs: 0)
            pass(2_000)
            jumps = []
            rates = []
        }
    }

    /// Landing is noticed a moment after it.
    private func areNear(_ jumps: [UInt64], _ expected: [UInt64]) -> Bool {
        jumps.count == expected.count && zip(jumps, expected).allSatisfy { max($0, $1) - min($0, $1) <= 20 }
    }

    @Test func aJumpThatLandsBehindIsMadeOnceMoreAndThePictureWaitsForTheRoom() {
        var seat = Seat(2_000, 1_200)
        seat.start()
        seat.fill = 1.1
        // The first lands 2 s late, and its buffer does not reach the room within a second. The next aims
        // 2 s ahead, and needs only 1.2 of them.
        let jumps = seat.go(to: 600_000)
        #expect(areNear(jumps, [600_000, 605_000]))
        #expect(abs(Int64(seat.heldMs) - 800) <= 20)
        #expect(abs(seat.offMs) <= 20)
        #expect(!seat.isHeld && seat.pauses == 0)
    }

    @Test func aBufferThatReachesTheRoomInAMomentIsNotGivenUp() {
        var seat = Seat(2_000)
        seat.start()
        seat.fill = 8
        #expect(seat.go(to: 600_000).count == 2)
        #expect(seat.loads == 1)
        #expect(abs(seat.offMs) <= 120)
    }

    @Test func aSegmentOnItsWayIsWaitedFor() {
        var seat = Seat(2_600)
        seat.start()
        seat.chunkMs = 4_000
        seat.segmentMs = 2_300
        #expect(seat.go(to: 600_000).count == 2)
        #expect(seat.loads == 1)
        #expect(abs(seat.offMs) <= 120)
    }

    @Test func aPlayerThatKnowsHowLongAJumpTakesNeedsOne() {
        var seat = Seat(1_600, 1_900, 1_500, 1_950, 2_300)
        seat.start()
        _ = seat.go(to: 600_000)
        for place: UInt64 in [1_200_000, 300_000, 2_400_000] {
            let loads = seat.loads
            _ = seat.go(to: place)
            // Landing a little short is put right from the buffer.
            #expect(seat.loads == loads + 1)
            #expect(abs(seat.offMs) <= 400)
        }
        // Even where a jump takes longer than a picture is usually held.
        var slow = Seat(7_000)
        slow.start()
        _ = slow.go(to: 600_000, for: 30_000)
        #expect(slow.go(to: 1_200_000).count == 1)
        #expect(abs(slow.offMs) <= 20)
    }

    @Test func aQuickPlayerIsNotAimedAhead() {
        var seat = Seat(300)
        seat.start()
        #expect(seat.go(to: 1_200_000) == [1_200_000])
        #expect(seat.go(to: 1_800_000) == [1_800_000])
        #expect(seat.heldMs == 0)
    }

    @Test func jumpsInsideTheBufferHaveACostOfTheirOwn() {
        // Decoding from the last keyframe takes up to 1.7 s, although nothing has to load.
        var seat = Seat(4_000)
        seat.decodeMs = { 700 + $0 % 10_000 / 10 }
        seat.start()
        seat.pass(20_000)
        for round in 0..<8 {
            let jumps = seat.go(to: seat.room.projectedPositionMs(at: seat.nowMs) + 7_000)
            #expect(jumps.count <= (round == 0 ? 2 : 1))
            #expect(abs(seat.offMs) <= 20)
        }
        #expect(seat.loads == 0)
    }

    @Test func theFirstJumpTellsLoadingAndDecodingApart() {
        // Quick to load and slow to decode: the second jump, inside the buffer, knows that already.
        var slow = Seat(200)
        slow.decodeMs = { _ in 3_000 }
        slow.decodesAfterLoading = true
        slow.start()
        slow.pass(1_000)
        #expect(slow.go(to: 600_000).count == 2)
        #expect(abs(slow.offMs) <= 20)
        // Slow to load and quick to decode: what is buffered by then needs no lead.
        var far = Seat(1_500)
        far.chunkMs = 6_000
        far.start()
        #expect(areNear(far.go(to: 600_000), [600_000, 601_500]))
    }

    @Test func aClockThatRunsForAnInstantIsNoLanding() {
        var seat = Seat(3_000)
        seat.start()
        seat.hear(2, paused: false, positionMs: 600_000)
        let flicker = PlayerReading(positionMs: 600_000, durationMs: 7_200_000, isLoading: false, isPaused: false, bufferedMs: [])
        #expect(seat.follower.settle(flicker, nowMs: seat.nowMs + 100).isEmpty)
        #expect(seat.follower.wait == .landing)
    }

    @Test func joiningAimsAheadByWhatOpeningTook() {
        var seat = Seat(1_500)
        seat.nowMs = 10_000
        seat.room = SyncplayMachine(localDeviceID: "me", commandID: 3, paused: false, positionMs: 100_000, lastUpdateMs: 10_000)
        seat.follower.costs.opened(in: 6_000)
        seat.carryOut(seat.follower.rejoin(seat.room, player: seat.reading, nowMs: seat.nowMs))
        seat.pass(10_000)
        #expect(seat.jumps == [102_000])
        #expect(abs(seat.offMs) <= 20)
    }

    @Test func aLostVideoOpensAgainWhereTheRoomWillBe() {
        var follower = RoomFollower()
        follower.costs.wentOutside(waitedMs: 2_000, thenMs: 1_000)
        func reopening(paused: Bool, durationMs: UInt64 = 7_200_000) -> LivePlaybackSnapshot {
            let room = SyncplayMachine(localDeviceID: "me", commandID: 1, paused: paused, positionMs: 60_000, lastUpdateMs: 0)
            return follower.reopening(room, durationMs: durationMs, nowMs: 30_000)
        }
        #expect(reopening(paused: false) == .init(positionMs: 90_000 + follower.costs.leadMs(loads: true), autoplay: true))
        #expect(reopening(paused: true) == .init(positionMs: 60_000, autoplay: false))
        #expect(reopening(paused: false, durationMs: 80_000).positionMs == 79_500)
    }

    @Test func aCommandThatWaitedIsCarriedOutForWhereTheRoomIsBy() {
        var seat = Seat(100)
        seat.start()
        let outcome = seat.room.apply(.remoteState(nowMs: seat.nowMs, fromDeviceID: "host", commandID: 2, paused: false, positionMs: 600_000))
        #expect(seat.follower.follow(outcome, player: seat.reading, nowMs: seat.nowMs + 5_000).contains(.seek(toMs: 605_000)))
    }

    @Test func goingOnAfterAPauseLoadsNothing() {
        var seat = Seat(2_000)
        seat.start()
        let here = seat.room.projectedPositionMs(at: seat.nowMs)
        seat.hear(2, paused: true, positionMs: here)
        seat.pass(3_000)
        seat.jumps = []
        seat.hear(3, paused: false, positionMs: here)
        seat.pass(3_000)
        #expect(seat.jumps.isEmpty)
        #expect(abs(seat.offMs) <= 20)
        // Nor does the viewer's own.
        let own = seat.room.apply(.localPause(nowMs: seat.nowMs, positionMs: UInt64(seat.position)))
        seat.carryOut(seat.follower.follow(own, player: seat.reading, nowMs: seat.nowMs))
        seat.jumps = []
        let on = seat.room.apply(.localPlay(nowMs: seat.nowMs, positionMs: UInt64(seat.position)))
        #expect(seat.follower.follow(on, player: seat.reading, nowMs: seat.nowMs) == [.play])
    }

    /// One that landed ahead of the room, and waits for it.
    private func held() -> Seat {
        var seat = Seat(3_000, 200)
        seat.start()
        seat.fill = 1.1
        _ = seat.go(to: 600_000, for: 5_000)
        #expect(seat.isHeld && !seat.isPaused && seat.pauses == 0)
        seat.jumps = []
        return seat
    }

    @Test func whateverTheRoomOrTheViewerDoesNextEndsAHold() {
        var sent = held()
        sent.hear(sent.room.commandID + 1, paused: false, positionMs: 30_000)
        #expect(!sent.isHeld && sent.jumps.count == 1)

        var paused = held()
        paused.hear(paused.room.commandID + 1, paused: true, positionMs: 601_000)
        paused.pass(2_000)
        #expect(!paused.isHeld && paused.isPaused && paused.position == 601_000)

        var viewer = held()
        let own = viewer.room.apply(.localSeek(nowMs: viewer.nowMs, positionMs: 20_000))
        viewer.carryOut(viewer.follower.follow(own, player: viewer.reading, nowMs: viewer.nowMs))
        #expect(!viewer.isHeld && viewer.jumps == [20_000])
    }

    @Test func aNudgeKeepsItsSpeedUntilTheGapIsClosed() {
        var seat = Seat(100)
        seat.start()
        seat.hear(positionMs: seat.room.projectedPositionMs(at: seat.nowMs) + 200)
        seat.pass(20_000)
        #expect(seat.rates.count == 2 && seat.rates.last == 1)
        #expect(abs(seat.offMs) <= 20)
    }

    @Test func aFinishedVideoStaysFinished() {
        var seat = Seat(100)
        seat.start()
        _ = seat.go(to: 7_199_800, for: 5_000)
        seat.position = 7_200_000
        seat.jumps = []
        seat.pass(5_000)
        #expect(seat.jumps.isEmpty)
    }
}
