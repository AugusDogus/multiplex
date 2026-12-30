import Foundation
import MultiplexCore
import Testing

private func u32(_ n: Int) -> [UInt8] { [24, 16, 8, 0].map { UInt8(truncatingIfNeeded: n >> $0) } }
private func u64(_ n: Int) -> [UInt8] { u32(n >> 32) + u32(n) }
private func box(_ type: String, _ content: [UInt8]...) -> [UInt8] {
    let inside = content.flatMap { $0 }
    return u32(inside.count + 8) + Array(type.utf8) + inside
}
private func zeros(_ n: Int) -> [UInt8] { Array(repeating: 0, count: n) }

private func track(_ id: Int, _ kind: String, scale: Int, edits: [UInt8] = []) -> [UInt8] {
    box("trak", box("tkhd", zeros(12), u32(id)), edits,
        box("mdia", box("mdhd", zeros(12), u32(scale)), box("hdlr", zeros(8), Array(kind.utf8))))
}
private func opening(edits: [UInt8] = []) -> Data {
    Data(box("ftyp", zeros(4)) + box("moov", track(1, "soun", scale: 48_000), track(2, "vide", scale: 24_000, edits: edits)))
}
private func run(_ id: Int, time: [UInt8], samples: [UInt8] = []) -> [UInt8] {
    box("traf", box("tfhd", zeros(4), u32(id)), box("tfdt", time), samples)
}

struct PieceStartTests {
    /// The numbers of a real film: listed at 3160 s, it starts at 3154.44.
    private let time = [1, 0, 0, 0] + u64(75_946_632)

    @Test func aPieceStartsWhereItsFirstPictureIs() throws {
        let piece = box("styp", zeros(4)) + box("moof", run(1, time: [1, 0, 0, 0] + u64(151_888_640)), run(2, time: time)) + box("mdat", zeros(64))
        #expect(abs(try #require(PieceStart.seconds(of: Data(piece), opening: opening())) - 3154.443) < 0.001)
        // Only its beginning is here yet.
        #expect(PieceStart.seconds(of: Data(piece.dropLast(60)), opening: opening()) != nil)
        let old = box("moof", run(2, time: zeros(4) + u32(24_000 * 25)))
        #expect(PieceStart.seconds(of: Data(old), opening: opening()) == 15)
    }

    @Test func picturesShownLaterThanDecodedCountFromWhenTheyAreShown() throws {
        // The first of two samples, with a data offset, lengths, sizes and delays: shown 2000 ticks later.
        let samples = box("trun", u32(0xb01), u32(2), u32(99), u32(1000), u32(50), u32(2000), u32(1000), u32(40), u32(5000))
        let piece = Data(box("moof", run(2, time: zeros(4) + u32(24_000 * 25), samples: samples)))
        #expect(abs(try #require(PieceStart.seconds(of: piece, opening: opening())) - 15.0833) < 0.001)
        // An edit list that takes the delay off again, after an entry of nothing.
        let edits = box("edts", box("elst", zeros(4) + u32(2), u32(0) + u32(-1) + u32(0x10000), u32(0) + u32(2000) + u32(0x10000)))
        #expect(PieceStart.seconds(of: piece, opening: opening(edits: edits)) == 15)
    }

    @Test func whatIsNoPieceSaysNothing() {
        for bytes in [[], [1, 2, 3], zeros(400), box("moof", run(9, time: zeros(8))), box("moof", box("traf", box("tfhd", zeros(2)))), u32(9_999_999) + Array("moof".utf8)] {
            #expect(PieceStart.seconds(of: Data(bytes), opening: opening()) == nil)
            #expect(PieceStart.seconds(of: Data(box("moof", run(2, time: time))), opening: Data(bytes)) == nil)
        }
    }

    @Test func whatIsLoadedBeginsAfterTheLastJump() {
        #expect(PieceStart.first(ofLatestIn: []) == nil)
        #expect(PieceStart.first(ofLatestIn: [3, 4, 5]) == 3)
        #expect(PieceStart.first(ofLatestIn: [0, 1, 2, 10, 11]) == 10)
        #expect(PieceStart.first(ofLatestIn: [10, 11, 12, 48, 49, 11, 12]) == 11, "it loads again what it had thrown away")
        #expect(PieceStart.first(ofLatestIn: [25, 26, 23, 24, 25]) == 23, "it went back for earlier ones")
    }
}
