import Foundation

/// The titles of an album, an artist, a collection or a playlist, as something to play.
public struct PlayList: Sendable, Equatable {
    public let items: [MediaItem]

    public init(_ items: [MediaItem]) { self.items = items }

    /// What Play starts: the chapter a spoken book is at, else the first title that plays. Photos open,
    /// and shows have pages of their own.
    public var first: MediaItem? {
        items.first { $0.playable == .audio && $0.placeMs() > 0 }
            ?? items.first { $0.playable == .audio || $0.playable == .video }
    }

    /// The songs, when there is more than one to mix.
    public var shuffles: [MediaItem] {
        let songs = items.filter { $0.playable == .audio }
        return songs.count > 1 ? songs : []
    }

    /// `4 songs`, `1 album`, and `7 items` for a mix.
    public var count: String {
        let types = Set(items.map(\.type))
        let one: String? = types.count == 1 ? ["track": "song", "album": "album"][types.first ?? ""] : nil
        return one.flatMap { MediaFormat.count(items.count, $0) } ?? MediaFormat.itemCount(items.count)
    }

    /// `4 songs · 11m`.
    public var summary: String {
        let length = MediaFormat.duration(ms: items.compactMap(\.duration).reduce(0, +))
        return [count, items.contains { $0.duration != nil } ? length : nil].compactMap(\.self).joined(separator: " · ")
    }
}
