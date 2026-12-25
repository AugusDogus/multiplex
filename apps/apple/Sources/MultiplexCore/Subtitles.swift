import Foundation

/// One timed text cue parsed from an external WebVTT or SRT subtitle file.
public struct SubtitleCue: Sendable, Equatable, Hashable {
    public let startMs: UInt64
    public let endMs: UInt64
    public let text: String

    public init(startMs: UInt64, endMs: UInt64, text: String) {
        self.startMs = startMs
        self.endMs = endMs
        self.text = text
    }

    public func contains(positionMs: UInt64) -> Bool {
        positionMs >= startMs && positionMs < endMs
    }
}

/// Parsed sidecar subtitle track for client-side overlay rendering.
public struct SubtitleTrack: Sendable, Equatable {
    public let streamID: Int
    public let cues: [SubtitleCue]

    public init(streamID: Int, cues: [SubtitleCue]) {
        self.streamID = streamID
        self.cues = cues
    }

    /// Concatenated text of cues active at `positionMs`, or `nil` when none apply.
    public func activeText(at positionMs: UInt64) -> String? {
        let active = cues.filter { $0.contains(positionMs: positionMs) }.map(\.text)
        guard !active.isEmpty else { return nil }
        return active.joined(separator: "\n")
    }
}

/// Pure-Swift parser for external Plex sidecar subtitles (WebVTT and SubRip SRT).
public enum SubtitleParser {
    public static func parse(_ raw: String) -> [SubtitleCue] {
        let normalized = raw
            .replacingOccurrences(of: "\u{FEFF}", with: "")
            .replacingOccurrences(of: "\r\n", with: "\n")
            .replacingOccurrences(of: "\r", with: "\n")

        let lines = normalized.components(separatedBy: "\n")
        var cues: [SubtitleCue] = []
        var index = 0

        while index < lines.count {
            let line = lines[index].trimmingCharacters(in: .whitespaces)
            guard let range = parseTimingLine(line) else {
                index += 1
                continue
            }
            index += 1
            var bodyLines: [String] = []
            while index < lines.count {
                let textLine = lines[index]
                if textLine.trimmingCharacters(in: .whitespaces).isEmpty {
                    break
                }
                bodyLines.append(textLine)
                index += 1
            }
            let cleaned = cleanText(bodyLines.joined(separator: "\n"))
            if !cleaned.isEmpty, range.endMs > range.startMs {
                cues.append(SubtitleCue(startMs: range.startMs, endMs: range.endMs, text: cleaned))
            }
        }
        return cues.sorted { $0.startMs < $1.startMs }
    }

    private static func parseTimingLine(_ line: String) -> (startMs: UInt64, endMs: UInt64)? {
        guard let arrowRange = line.range(of: "-->") else { return nil }
        let startRaw = line[..<arrowRange.lowerBound].trimmingCharacters(in: .whitespaces)
        let afterArrow = line[arrowRange.upperBound...].trimmingCharacters(in: .whitespaces)
        let endRaw = afterArrow.split(whereSeparator: { $0 == " " || $0 == "\t" }).first.map(String.init) ?? ""
        guard let startMs = parseTimestamp(startRaw), let endMs = parseTimestamp(endRaw) else {
            return nil
        }
        return (startMs, endMs)
    }

    private static func parseTimestamp(_ value: String) -> UInt64? {
        let canonical = value.replacingOccurrences(of: ",", with: ".")
        let parts = canonical.split(separator: ":")
        let hours: UInt64
        let minutes: UInt64
        let secondsPart: Substring
        switch parts.count {
        case 3:
            guard let h = UInt64(parts[0]), let m = UInt64(parts[1]) else { return nil }
            hours = h
            minutes = m
            secondsPart = parts[2]
        case 2:
            guard let m = UInt64(parts[0]) else { return nil }
            hours = 0
            minutes = m
            secondsPart = parts[1]
        default:
            return nil
        }
        let secComponents = secondsPart.split(separator: ".", maxSplits: 1)
        guard let first = secComponents.first, let wholeSec = UInt64(first),
              // Past any real running time, and small enough that the arithmetic cannot overflow.
              hours < 1_000, minutes < 1_000_000, wholeSec < 1_000_000
        else { return nil }
        let millis: UInt64
        if secComponents.count == 2 {
            let frac = String(secComponents[1].prefix(3)).padding(toLength: 3, withPad: "0", startingAt: 0)
            guard let parsed = UInt64(frac) else { return nil }
            millis = parsed
        } else {
            millis = 0
        }
        return (((hours * 60) + minutes) * 60 + wholeSec) * 1000 + millis
    }

    private static func cleanText(_ text: String) -> String {
        var cleaned = text
        cleaned = cleaned.replacingOccurrences(of: #"<[^>]+>"#, with: "", options: .regularExpression)
        cleaned = cleaned.replacingOccurrences(of: #"\{\\[^}]+\}"#, with: "", options: .regularExpression)
        cleaned = cleaned
            .replacingOccurrences(of: "&amp;", with: "&")
            .replacingOccurrences(of: "&lt;", with: "<")
            .replacingOccurrences(of: "&gt;", with: ">")
            .replacingOccurrences(of: "&quot;", with: "\"")
            .replacingOccurrences(of: "&#39;", with: "'")
            .replacingOccurrences(of: "&nbsp;", with: " ")
        return cleaned.trimmingCharacters(in: .whitespacesAndNewlines)
    }
}
