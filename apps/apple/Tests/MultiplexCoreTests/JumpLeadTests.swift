import MultiplexCore
import Testing

@Suite("Jumps that keep a player with its room")
struct JumpLeadTests {
    /// Half a minute of ticks for a player that needs `resumeMs` to go on after each jump, the last of
    /// them for all that follow: how far behind the room it was at each landing.
    private func landings(_ resumeMs: Int64...) -> [Int64] {
        var lead = JumpLead()
        var room = SyncplayMachine(localDeviceID: "me", commandID: 3, paused: false, positionMs: 10_000, lastUpdateMs: 0)
        var target: Int64 = 0
        var goesOnAt: Int64 = 0
        var behind: [Int64] = []
        for nowMs in stride(from: Int64(1_000), through: 30_000, by: 1_000) {
            let playerMs = nowMs < goesOnAt ? nil : UInt64(target + nowMs - goesOnAt)
            let outcome = room.apply(.remoteState(
                nowMs: UInt64(nowMs), fromDeviceID: "host", commandID: 3, paused: false,
                positionMs: UInt64(10_000 + nowMs), localPositionMs: playerMs
            ))
            guard case let .hardSeek(jump, _) = lead.aim(outcome, playerMs: playerMs) else { continue }
            target = Int64(jump)
            goesOnAt = nowMs + resumeMs[min(behind.count, resumeMs.count - 1)]
            behind.append(10_000 + goesOnAt - target)
        }
        return behind
    }

    @Test func aPlayerSlowToGoOnStillCatchesUp() {
        // Near enough at once.
        #expect(landings(200) == [200])
        // The third jump knows what the second lost.
        #expect(landings(1_300) == [1_300, 1_300, 0])
        #expect(landings(4_500) == [4_500, 4_500, 0])
        // A slow fetch says nothing about the jump after it.
        #expect(landings(4_000, 200) == [4_000, 200])
    }
}
