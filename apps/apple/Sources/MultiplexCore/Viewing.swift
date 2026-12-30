import Foundation

/// Where Plex counts a view and drops the place, unless the server's owner moved the point.
public enum WatchRule {
    static let videoFraction = 0.9
    /// Audio keeps its place almost to the end.
    static let audioFraction = 0.991
    /// A stream can end a little short of the length Plex lists. One that ends earlier broke off.
    static let endFraction = 0.95

    public static func isWatched(positionMs: UInt64, durationMs: UInt64, isAudio: Bool) -> Bool {
        durationMs > 0 && Double(positionMs) >= Double(durationMs) * (isAudio ? audioFraction : videoFraction)
    }

    /// Where playback got to: the very end once the stream has `ended`.
    public static func reached(positionMs: UInt64, durationMs: UInt64, ended: Bool) -> UInt64 {
        ended && !endsEarly(positionMs: positionMs, durationMs: durationMs) ? durationMs : min(positionMs, durationMs)
    }

    /// Whether a stream that ends here broke off: players take a server that is gone for the end.
    public static func endsEarly(positionMs: UInt64, durationMs: UInt64) -> Bool {
        Double(positionMs) < Double(durationMs) * endFraction
    }
}

/// One `/:/timeline` report.
public struct ProgressReport: Sendable, Equatable {
    public let ratingKey: String
    public let state: TimelineState
    public let positionMs: UInt64
    public let durationMs: UInt64
    /// Whether Plex counts this viewing by now.
    public let isWatched: Bool
    /// The last place past the start and short of the end; `nil` when there was none.
    public let placeMs: UInt64?

    public init(
        ratingKey: String, state: TimelineState, positionMs: UInt64, durationMs: UInt64,
        isWatched: Bool, placeMs: UInt64?
    ) {
        self.ratingKey = ratingKey
        self.state = state
        self.positionMs = positionMs
        self.durationMs = durationMs
        self.isWatched = isWatched
        self.placeMs = placeMs
    }
}

/// How one viewing went so far, which says what to report outside the usual clock.
public struct Viewing: Sendable, Equatable {
    public enum Turn: Sendable, Equatable {
        /// Past its start: Plex counts a report from the end only after one from here.
        case underway
        /// Far enough to count.
        case watched
    }

    /// How far in the first report from past the start is due; half of anything shorter than twice this.
    static let underwayMs: UInt64 = 5_000

    public let isAudio: Bool
    /// The last place past the start and short of the end.
    public private(set) var placeMs: UInt64?
    private var isUnderway = false
    private var isWatched = false

    public init(isAudio: Bool) { self.isAudio = isAudio }

    /// Notes where playback is. Returns the turn it took, which is worth a report at once.
    public mutating func note(positionMs: UInt64, durationMs: UInt64) -> Turn? {
        guard durationMs > 0, positionMs > 0 else { return nil }
        if WatchRule.isWatched(positionMs: positionMs, durationMs: durationMs, isAudio: isAudio) {
            defer { isWatched = true }
            return isWatched ? nil : .watched
        }
        placeMs = positionMs
        guard !isUnderway, positionMs >= min(Self.underwayMs, durationMs / 2) else { return nil }
        isUnderway = true
        return .underway
    }
}

/// Delivers playback reports, one at a time, so that Plex counts each viewing once. Plex counts a view
/// for a report from the end when the one it heard before was from somewhere past the start. Reports
/// can get lost on the way, so this keeps to what the server accepted.
@MainActor
public final class ViewingReporter {
    private enum Heard: Equatable {
        case nothing
        case underway(String)
        case counted(String)
    }

    private var heard = Heard.nothing
    /// What the server has of each viewing, by its `id`.
    private var known: [String: KnownPlace] = [:]

    public init() {}

    /// What the server had of a title when it was opened.
    public func opens(_ id: String, _ place: KnownPlace?) { known[id] = place }

    /// What the server is known to have by now.
    public func known(_ id: String) -> KnownPlace? { known[id] }

    /// Whether the server owes the viewing `id` a view for `report`, were it to get lost.
    public func owes(_ report: ProgressReport, id: String) -> Bool {
        report.isWatched && heard != .counted(id)
    }

    /// `id` tells viewings of equal rating keys on two servers apart.
    public func send(
        _ report: ProgressReport, id: String, context: PlexContext, server: VerifiedServer
    ) async throws(PlexError) {
        if report.isWatched, heard != .underway(id), heard != .counted(id), let placeMs = report.placeMs {
            try await PlexLibrary.timeline(
                context, server, ratingKey: report.ratingKey, state: .playing, timeMs: placeMs, durationMs: report.durationMs
            )
        }
        try await PlexLibrary.timeline(
            context, server, ratingKey: report.ratingKey, state: report.state, timeMs: report.positionMs, durationMs: report.durationMs
        )
        let views = known[id]?.viewCount ?? 0
        known[id] = KnownPlace(
            offsetMs: report.isWatched ? 0 : report.positionMs,
            viewCount: report.isWatched && heard != .counted(id) ? views + 1 : views
        )
        heard = report.isWatched ? .counted(id) : report.positionMs > 0 ? .underway(id) : .nothing
    }
}
