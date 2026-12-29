#if os(iOS)
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Elapsed time, the bar, total time. Dragging anywhere along the bar previews the position and
/// seeks on release.
struct Scrubber: View {
    let positionMs: UInt64
    let durationMs: UInt64
    let onSeek: (UInt64) -> Void
    let onDrag: () -> Void
    /// Where the finger is, as a share of the bar, while dragging.
    @State private var dragged: Double?
    @Environment(\.multiplexTheme) private var theme

    private var fraction: Double {
        dragged ?? (durationMs > 0 ? min(1, Double(positionMs) / Double(durationMs)) : 0)
    }

    private var shownMs: UInt64 {
        dragged.map { UInt64(($0 * Double(durationMs)).rounded()) } ?? min(positionMs, durationMs)
    }

    var body: some View {
        HStack(spacing: theme.gap * 0.7) {
            time(shownMs)
            bar
            time(durationMs)
        }
    }

    private func time(_ ms: UInt64) -> some View {
        Text(PlaybackClock.text(ms))
            .font(theme.font(.overline).monospacedDigit())
            .foregroundStyle(theme.palette.textPrimary.color)
            .lineLimit(1)
            .fixedSize()
            .accessibilityHidden(true)
    }

    private var bar: some View {
        let height = CGFloat(MultiplexTokens.Primitive.transportScrubberHeightPx) * (dragged == nil ? 1.5 : 2.2)
        return GeometryReader { proxy in
            let width = max(1, proxy.size.width)
            ZStack(alignment: .leading) {
                Capsule().fill(theme.palette.textPrimary.color.opacity(0.3))
                Capsule().fill(theme.palette.accent.color).frame(width: width * fraction)
            }
            .frame(height: height)
            .frame(maxHeight: .infinity)
            .contentShape(Rectangle())
            .gesture(
                DragGesture(minimumDistance: 0)
                    .onChanged { value in
                        dragged = min(1, max(0, value.location.x / width))
                        onDrag()
                    }
                    .onEnded { value in
                        let target = min(1, max(0, value.location.x / width))
                        dragged = nil
                        onSeek(UInt64((target * Double(durationMs)).rounded()))
                    }
            )
        }
        .frame(height: 44)
        .accessibilityElement(children: .ignore)
        .accessibilityLabel("Playback position")
        .accessibilityValue("\(PlaybackClock.text(shownMs)) of \(PlaybackClock.text(durationMs))")
        .accessibilityAdjustableAction { direction in
            switch direction {
            case .increment: onSeek(PlaybackClock.skipped(from: positionMs, back: false, durationMs: durationMs))
            case .decrement: onSeek(PlaybackClock.skipped(from: positionMs, back: true, durationMs: durationMs))
            @unknown default: break
            }
        }
    }
}
#endif
