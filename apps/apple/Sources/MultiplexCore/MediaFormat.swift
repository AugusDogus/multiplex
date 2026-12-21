import Foundation

/// Display formatting shared with Web, Desktop, Android and consoles. Every output is pinned by
/// `formatting` vectors in `spec/conformance/parity.contract.json`.
public enum MediaFormat {
    /// `S1 · E1`, or `E9` without a season; `nil` without an episode index.
    public static func episodeCode(season: Int?, episode: Int?) -> String? {
        switch (season, episode) {
        case let (season?, episode?): "S\(season) · E\(episode)"
        case let (nil, episode?): "E\(episode)"
        default: nil
        }
    }

    /// `1m`, `45m`, `1h`, `2h 1m`. Rounds to the nearest minute with a one-minute floor; `nil`
    /// for missing, zero or negative durations.
    public static func duration(ms: Double?) -> String? {
        guard let ms, ms.isFinite, ms > 0 else { return nil }
        let totalMinutes = max(1, Int((ms / 60_000).rounded()))
        let hours = totalMinutes / 60
        let minutes = totalMinutes % 60
        if hours == 0 { return "\(minutes)m" }
        return minutes == 0 ? "\(hours)h" : "\(hours)h \(minutes)m"
    }

    /// `45m left`, `2h 1m left`: time remaining after `viewOffsetMs`, never below `1m left`.
    public static func remaining(durationMs: Double?, viewOffsetMs: Double?) -> String? {
        guard let durationMs, durationMs.isFinite, durationMs > 0 else { return nil }
        let left = max(1, durationMs - max(0, viewOffsetMs ?? 0))
        return duration(ms: left).map { "\($0) left" }
    }

    /// `0 items`, `1 item`, `42 items`.
    public static func itemCount(_ count: Int) -> String {
        count == 1 ? "1 item" : "\(count) items"
    }
}

extension MediaItem {
    /// `S1 · E1` for episodes; `nil` for everything else.
    public var episodeCode: String? {
        guard type == "episode" else { return nil }
        return MediaFormat.episodeCode(season: parentIndex, episode: index)
    }

    /// Runtime such as `2h 24m`, or `nil` without a duration.
    public var runtimeLabel: String? {
        MediaFormat.duration(ms: duration)
    }
}
