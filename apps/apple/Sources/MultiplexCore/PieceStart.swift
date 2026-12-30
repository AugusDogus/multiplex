import Foundation

/// Where in the film a piece of an MP4 stream starts, by the time stamps in it.
///
/// Video that Plex sends as it is can only be cut at some of its pictures, so a piece starts seconds
/// before or after the time in the playlist.
public enum PieceStart {
    /// Plex starts the time stamps of every film here, so that none is ever below zero.
    private static let plexStartSeconds = 10.0

    /// Seconds into the film of the first picture in `piece`, of which the beginning is enough; `nil`
    /// when it does not say. `opening` is what the stream sends ahead of its pieces.
    public static func seconds(of piece: Data, opening: Data) -> Double? {
        guard let video = Box(piece: opening).all("moov", "trak").first(where: { $0.first("mdia", "hdlr")?.type(at: 8) == "vide" }),
              let header = video.first("tkhd"), let id = header.number(at: header.isLong ? 20 : 12),
              let clock = video.first("mdia", "mdhd"), let scale = clock.number(at: clock.isLong ? 20 : 12), scale > 0,
              let run = Box(piece: piece).all("moof", "traf").first(where: { $0.first("tfhd")?.number(at: 4) == id }),
              let decoded = run.first("tfdt").flatMap({ $0.isLong ? $0.wide(at: 4) : $0.number(at: 4) })
        else { return nil }
        let shown = decoded + (run.first("trun").flatMap(delay) ?? 0) - (video.first("edts", "elst").flatMap(cutOff) ?? 0)
        return Double(shown) / Double(scale) - plexStartSeconds
    }

    /// The first piece of what a player has loaded without a gap, by the numbers of the pieces in the order
    /// it `asked` for them. A jump to a place that is not loaded begins anew.
    public static func first(ofLatestIn asked: [Int]) -> Int? {
        guard let last = asked.last else { return nil }
        var loaded = last...last
        for number in asked.dropLast().reversed() {
            guard loaded.lowerBound - 1 <= number, number <= loaded.upperBound + 1 else { break }
            loaded = min(loaded.lowerBound, number)...max(loaded.upperBound, number)
        }
        return loaded.lowerBound
    }

    /// How long after it is decoded the first picture is shown.
    private static func delay(_ run: Box) -> Int64? {
        guard let flags = run.number(at: 0), flags & 0x800 != 0 else { return nil }
        // What comes before it: a data offset and flags for the first one, then its length, size and flags.
        let before = [0x1, 0x4, 0x100, 0x200, 0x400].count { flags & $0 != 0 }
        return run.number(at: 8 + before * 4).map { Int64(Int32(truncatingIfNeeded: $0)) }
    }

    /// How much the track's edit list leaves out at the beginning.
    private static func cutOff(_ edits: Box) -> Int64? {
        let size = edits.isLong ? 20 : 12
        for entry in 0..<min(edits.number(at: 4) ?? 0, 4) {
            let at = 8 + Int(entry) * size + (edits.isLong ? 8 : 4)
            guard let time = edits.isLong ? edits.wide(at: at) : edits.number(at: at).map({ Int64(Int32(truncatingIfNeeded: $0)) }) else { return nil }
            // An entry of nothing says -1.
            if time >= 0 { return time }
        }
        return nil
    }
}

/// What is in one box of an MP4 file.
private struct Box {
    let bytes: ArraySlice<UInt8>

    init(piece: Data) { bytes = ArraySlice(piece) }
    private init(_ bytes: ArraySlice<UInt8>) { self.bytes = bytes }

    /// Whether its times take eight bytes.
    var isLong: Bool { bytes.first == 1 }

    func number(at offset: Int) -> Int64? {
        let at = bytes.startIndex + offset
        guard at + 4 <= bytes.endIndex else { return nil }
        return bytes[at..<at + 4].reduce(0) { $0 << 8 | Int64($1) }
    }

    func wide(at offset: Int) -> Int64? {
        guard let high = number(at: offset), let low = number(at: offset + 4), high < 1 << 31 else { return nil }
        return high << 32 | low
    }

    func type(at offset: Int) -> String? {
        let at = bytes.startIndex + offset
        return at + 4 <= bytes.endIndex ? String(decoding: bytes[at..<at + 4], as: UTF8.self) : nil
    }

    /// The boxes at the end of `path`. One that is cut off counts as far as it goes.
    func all(_ path: String...) -> [Box] {
        path.reduce([self]) { boxes, type in boxes.flatMap { $0.inside(type) } }
    }

    func first(_ path: String...) -> Box? {
        path.reduce(self as Box?) { box, type in box?.inside(type).first }
    }

    private func inside(_ type: String) -> [Box] {
        var found: [Box] = []
        var rest = self
        while let size = rest.number(at: 0), size >= 8, let name = rest.type(at: 4) {
            if name == type { found.append(Box(rest.bytes.prefix(Int(min(size, Int64(Int32.max)))).dropFirst(8))) }
            rest = Box(rest.bytes.dropFirst(Int(min(size, Int64(Int32.max)))))
        }
        return found
    }
}
