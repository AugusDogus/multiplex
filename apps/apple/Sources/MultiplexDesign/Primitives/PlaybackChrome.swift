#if os(iOS) || os(tvOS)
import MultiplexDesignTokens
import SwiftUI

/// Watch Together sync indicator shown in the transport header.
public enum MultiplexSyncState: Sendable, Equatable {
    case solo
    case inSync
    case correcting(rate: Double)
    /// Come from the episode before, with the others on their way. The room has not started yet.
    case gathering
    /// The SyncPlay socket dropped and is being re-opened.
    case reconnecting
    /// The SyncPlay socket dropped; the room is no longer in sync until reconnected.
    case disconnected
}

/// `1:05`, `1:02:09`: a position or duration on the player's clock.
public enum PlaybackClock {
    /// How far the skip buttons, double taps and Apple TV left and right presses jump.
    public static let skipMs: UInt64 = 10_000

    public static func text(_ ms: UInt64) -> String {
        let total = ms / 1000
        let (hours, minutes, seconds) = (total / 3600, total / 60 % 60, total % 60)
        let mm = minutes < 10 && hours > 0 ? "0\(minutes)" : "\(minutes)"
        let ss = seconds < 10 ? "0\(seconds)" : "\(seconds)"
        return hours > 0 ? "\(hours):\(mm):\(ss)" : "\(mm):\(ss)"
    }

    /// `positionMs` one skip back or forward, kept inside the item.
    public static func skipped(from positionMs: UInt64, back: Bool, durationMs: UInt64) -> UInt64 {
        back ? (positionMs > skipMs ? positionMs - skipMs : 0) : min(durationMs, positionMs + skipMs)
    }
}

/// Circular Liquid Glass top-bar icon button for the cinema player.
public struct MultiplexDeckCircleIcon: View {
    let systemImage: String
    @Environment(\.multiplexTheme) private var theme

    public init(systemImage: String) {
        self.systemImage = systemImage
    }

    nonisolated public static func diameter(for theme: MultiplexTheme) -> CGFloat {
        max(theme.size(.body) * 1.9, theme.sheetRadius * 2.75)
    }

    public var body: some View {
        let size = Self.diameter(for: theme)
        Image(systemName: systemImage)
            .font(.system(size: max(theme.size(.overline), theme.sheetRadius), weight: .semibold))
            .foregroundStyle(theme.palette.textPrimary.color)
            .frame(width: size, height: size)
            .multiplexGlass(in: Circle(), interactive: true)
    }
}
#endif
