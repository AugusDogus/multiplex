#if canImport(SwiftUI)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// How far along the program on a channel is.
struct LiveProgress: Equatable {
    /// `nil` when the guide does not give the program's times.
    let fraction: Double?
    /// `−13:44`.
    let remaining: String?
    /// `LIVE`, or how far behind the broadcast a paused channel is.
    let label: String
}

extension AppModel {
    /// Every stream runs a little behind its server; only a pause puts it this far back.
    private static let pausedBehindMs: UInt64 = 60_000

    func liveTitle(at now: Date) -> LiveTitle {
        LiveTitle(channel: liveChannel, program: liveProgram(at: now)?.item, tuned: player.current)
    }

    func liveProgress(at now: Date) -> LiveProgress {
        let moment = player.broadcastTime(at: now)
        let program = liveProgram(at: now)
        let behindMs = player.controller.state.behindLiveMs
        return LiveProgress(
            fraction: program?.progress(at: moment),
            remaining: program?.remainingMs(at: moment).map { "−\(PlaybackClock.text($0))" },
            label: behindMs > Self.pausedBehindMs ? "\(PlaybackClock.text(behindMs)) behind live" : "LIVE"
        )
    }
}

/// Redraws what follows the broadcast every second, and keeps the guide it reads from current: a
/// channel left on outlasts the listings it was opened with.

/// Redraws what follows the broadcast every second.
struct LiveClock<Content: View>: View {
    @ViewBuilder let content: (Date) -> Content

    var body: some View {
        TimelineView(.periodic(from: .now, by: 1)) { content($0.date) }
    }
}

#if os(iOS)
/// The program's progress under a channel on a phone or tablet. It is not for scrubbing.
struct LiveProgressBar: View {
    let progress: LiveProgress
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        VStack(alignment: .leading, spacing: theme.gap / 3) {
            if let fraction = progress.fraction {
                Capsule()
                    .fill(theme.palette.textPrimary.color.opacity(0.25))
                    .overlay(alignment: .leading) {
                        GeometryReader { proxy in
                            Capsule().fill(theme.palette.live.color).frame(width: proxy.size.width * fraction)
                        }
                    }
                    .frame(height: CGFloat(MultiplexTokens.Primitive.transportScrubberHeightPx))
            }
            HStack {
                Label(progress.label, systemImage: "dot.radiowaves.left.and.right")
                    .foregroundStyle(theme.palette.live.color)
                Spacer()
                if let remaining = progress.remaining {
                    Text(remaining).foregroundStyle(theme.palette.textPrimary.color).monospacedDigit()
                }
            }
            .font(theme.font(.caption).weight(.semibold))
        }
        .accessibilityElement(children: .combine)
    }
}
#endif
#endif
