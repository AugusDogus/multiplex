#if os(iOS) || os(tvOS)
import AVFoundation
import Foundation
import MultiplexCore
import os

/// Tells how far AVPlayer's clock is ahead of the film while the server sends the video as it is.
///
/// Such video is cut where the film allows, seconds away from the times in the playlist. AVPlayer takes
/// the playlist's word for the first piece after each opening and each jump that leaves what it has
/// loaded, and every such jump can add to what it is off. The pieces themselves have the right time.
@MainActor
final class PieceClock {
    private static let log = Logger(subsystem: "gg.multiplex", category: "PieceClock")
    /// More than AVPlayer can be off. Anything else is a stream that keeps some other time.
    private static let furthest = 60.0
    private static let intoPiece = 0.5
    /// The right place can turn out to be in a piece of its own.
    private static let attempts = 3
    /// How long AVPlayer may take to say which piece it loaded.
    private static let patience = Duration.seconds(2)
    /// The time stamps come ahead of all pictures and sound.
    private nonisolated static let headBytes = 1 << 20

    /// What to add to a time in the film for AVPlayer's own.
    private(set) var ahead = 0.0
    private let item: AVPlayerItem
    private var isKnown: Bool
    private var pieces: [(asked: Date, number: Int, url: URL)] = []
    private var openingURL: URL?
    private var listener: Task<Void, Never>?

    /// A stream opened at 0 begins with the first piece, which is in its place.
    init(_ item: AVPlayerItem, opensAtMs: UInt64) {
        self.item = item
        isKnown = opensAtMs == 0
        let requests = item.metrics(forType: AVMetricHLSMediaSegmentRequestEvent.self)
        listener = Task { [weak self] in
            do {
                for try await request in requests { self?.note(request) }
            } catch {
                // Without them the clock stays as the playlist has it.
            }
        }
    }

    isolated deinit { listener?.cancel() }

    private func note(_ request: AVMetricHLSMediaSegmentRequestEvent) {
        guard let url = request.url ?? request.mediaResourceRequestEvent?.url else { return }
        if request.isMapSegment {
            openingURL = url
        } else if let number = Int(url.lastPathComponent.prefix(while: \.isNumber)) {
            pieces.append((request.mediaResourceRequestEvent?.requestStartTime ?? .now, number, url))
        }
    }

    /// Whether `seconds` into the film is known to be loaded, so that going there leaves the clock as it is.
    func holds(_ seconds: Double) -> Bool { isKnown && loaded(around: seconds + ahead) != nil }

    /// Takes `player` to `seconds` into the film, and again once it is known where it really landed.
    func go(to seconds: Double, with player: AVPlayer) async {
        var before = loaded(around: player.currentTime().seconds)
        var start = Date.now
        // Sent to the very edge of a piece, AVPlayer loads the ones before it, and the server starts over.
        await seek(player, to: seconds + Self.intoPiece)
        for _ in 0..<Self.attempts {
            guard let now = await arrival(of: player), !player.isExternalPlaybackActive else { break }
            let isNew = before?.overlaps(now) != true
            if isKnown, !isNew { break }
            // An opening asks for its first piece before it is told where to go.
            guard let found = await measure(player, since: isKnown || before != nil && isNew ? start : .distantPast), !Task.isCancelled else { break }
            isKnown = true
            ahead = found
            Self.log.info("The player's clock is \(found, format: .fixed(precision: 3), privacy: .public) s ahead of the film")
            before = now
            start = .now
            await seek(player, to: seconds)
        }
        // Nothing was found out, or nothing has changed.
        if !Task.isCancelled, abs(player.currentTime().seconds - ahead - seconds) > 0.01 { await seek(player, to: seconds) }
    }

    private func seek(_ player: AVPlayer, to seconds: Double) async {
        let target = CMTime(seconds: max(0, seconds + ahead), preferredTimescale: 1000)
        _ = await player.seek(to: target, toleranceBefore: .zero, toleranceAfter: .zero)
    }

    /// What is loaded where `player` is, which can take a moment after it got there.
    private func arrival(of player: AVPlayer) async -> ClosedRange<Double>? {
        let deadline = ContinuousClock.now + Self.patience
        while !Task.isCancelled {
            if let range = loaded(around: player.currentTime().seconds) { return range }
            guard ContinuousClock.now < deadline else { return nil }
            try? await Task.sleep(for: .milliseconds(50))
        }
        return nil
    }

    private func loaded(around seconds: Double) -> ClosedRange<Double>? {
        item.loadedTimeRanges.map(\.timeRangeValue)
            .filter { $0.start.isNumeric && $0.end.isNumeric && $0.start < $0.end }
            .map { $0.start.seconds...$0.end.seconds }
            .first { $0.lowerBound - 0.1 <= seconds && seconds < $0.upperBound }
    }

    /// The first piece of what is loaded now, where AVPlayer says that this begins. It has asked for one since `start`.
    private func measure(_ player: AVPlayer, since start: Date) async -> Double? {
        let deadline = ContinuousClock.now + Self.patience
        while ContinuousClock.now < deadline, !Task.isCancelled {
            if pieces.contains(where: { $0.asked >= start }), let first = first(), let openingURL,
               let filmStart = await Self.start(of: first, opening: openingURL),
               // It may have gone on to load an earlier one meanwhile.
               first == self.first(), let range = loaded(around: player.currentTime().seconds), abs(range.lowerBound - filmStart) < Self.furthest {
                return range.lowerBound - filmStart
            }
            try? await Task.sleep(for: .milliseconds(50))
        }
        return nil
    }

    /// The piece that begins what is loaded now.
    private func first() -> URL? {
        let asked = pieces.sorted { $0.asked < $1.asked }
        guard let number = PieceStart.first(ofLatestIn: asked.map(\.number)) else { return nil }
        return asked.last { $0.number == number }?.url
    }

    private nonisolated static func start(of piece: URL, opening: URL) async -> Double? {
        do {
            let (opening, _) = try await URLSession.shared.data(from: opening)
            let (bytes, _) = try await URLSession.shared.bytes(from: piece)
            var head = Data()
            for try await byte in bytes {
                head.append(byte)
                if head.count % 16_384 == 0 {
                    if let start = PieceStart.seconds(of: head, opening: opening) { return start }
                    if head.count >= headBytes { return nil }
                }
            }
            return PieceStart.seconds(of: head, opening: opening)
        } catch {
            return nil
        }
    }
}
#endif
