#if os(iOS) || os(tvOS)
import MultiplexDesignTokens
import SwiftUI

/// Watch Together sync indicator shown in the transport.
public enum MultiplexSyncState: Sendable, Equatable {
    case solo
    case inSync
    case correcting(rate: Double)
}

/// Player transport: scrubber, play/pause, skip and a trailing accessory (AirPlay, Watch
/// Together). Floats on glass, which withdraws over HDR video via `chromeBackdrop`.
public struct MultiplexTransport<Accessory: View>: View {
    public typealias SyncState = MultiplexSyncState

    let title: String
    let positionMs: UInt64
    let durationMs: UInt64?
    let isPlaying: Bool
    let sync: SyncState
    let onTogglePlay: () -> Void
    let onSeek: (UInt64) -> Void
    let accessory: Accessory
    @State private var isScrubbing = false
    @State private var scrubFraction: Double = 0
    @Environment(\.multiplexTheme) private var theme
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var horizontalSizeClass
    #endif

    /// Skip interval for the back/forward buttons and tvOS left/right presses.
    public static var skipMs: UInt64 { 10_000 }

    public init(
        title: String,
        positionMs: UInt64,
        durationMs: UInt64?,
        isPlaying: Bool,
        sync: SyncState = .solo,
        onTogglePlay: @escaping () -> Void,
        onSeek: @escaping (UInt64) -> Void,
        @ViewBuilder accessory: () -> Accessory
    ) {
        self.title = title
        self.positionMs = positionMs
        self.durationMs = durationMs
        self.isPlaying = isPlaying
        self.sync = sync
        self.onTogglePlay = onTogglePlay
        self.onSeek = onSeek
        self.accessory = accessory()
    }

    private var isLive: Bool { durationMs == nil }
    private var fraction: Double {
        guard let durationMs, durationMs > 0 else { return 0 }
        return min(1, Double(positionMs) / Double(durationMs))
    }
    private var displayedPositionMs: UInt64 {
        guard isScrubbing, let durationMs, durationMs > 0 else { return positionMs }
        return UInt64((min(1, max(0, scrubFraction)) * Double(durationMs)).rounded())
    }

    public var body: some View {
        let isCompact: Bool = {
            #if os(iOS)
            return horizontalSizeClass == .compact
            #else
            return false
            #endif
        }()
        VStack(alignment: .leading, spacing: theme.gap / 2) {
            HStack(spacing: theme.gap / 2) {
                Text(title).font(theme.font(.title)).lineLimit(1).truncationMode(.tail)
                Spacer(minLength: theme.gap / 2)
                if isCompact {
                    Text(isLive ? "LIVE" : "\(Self.clock(displayedPositionMs)) / \(Self.clock(durationMs ?? 0))")
                        .font(theme.font(.caption).monospacedDigit())
                        .foregroundStyle(isLive ? theme.palette.live.color : theme.palette.textSecondary.color)
                        .lineLimit(1)
                }
                syncBadge
            }
            scrubber
            if isCompact {
                HStack(spacing: theme.gap) {
                    Spacer(minLength: 0)
                    Button { skip(back: true) } label: { Image(systemName: "gobackward.10") }
                        .accessibilityLabel("Back 10 seconds")
                        .disabled(isLive)
                    Button(action: onTogglePlay) { Image(systemName: isPlaying ? "pause.fill" : "play.fill") }
                        .accessibilityLabel(isPlaying ? "Pause" : "Play")
                    Button { skip(back: false) } label: { Image(systemName: "goforward.10") }
                        .accessibilityLabel("Forward 10 seconds")
                        .disabled(isLive)
                    Spacer(minLength: 0)
                }
                .font(theme.font(.title))
                .multiplexGlassButton()

                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: theme.gap / 2) {
                        accessory
                    }
                }
                .font(theme.font(.body))
                .multiplexGlassButton()
            } else {
                HStack(spacing: theme.gap) {
                    Button { skip(back: true) } label: { Image(systemName: "gobackward.10") }
                        .accessibilityLabel("Back 10 seconds")
                        .disabled(isLive)
                    Button(action: onTogglePlay) { Image(systemName: isPlaying ? "pause.fill" : "play.fill") }
                        .accessibilityLabel(isPlaying ? "Pause" : "Play")
                    Button { skip(back: false) } label: { Image(systemName: "goforward.10") }
                        .accessibilityLabel("Forward 10 seconds")
                        .disabled(isLive)
                    Spacer()
                    Text(isLive ? "LIVE" : "\(Self.clock(displayedPositionMs)) / \(Self.clock(durationMs ?? 0))")
                        .font(theme.font(.caption).monospacedDigit())
                        .foregroundStyle(isLive ? theme.palette.live.color : theme.palette.textSecondary.color)
                    accessory
                }
                .font(theme.font(.title))
                .multiplexGlassButton()
            }
        }
        .padding(theme.gap)
        .frame(maxWidth: .infinity)
        .frame(minHeight: theme.vh(MultiplexTokens.Primitive.transportBarHeightVh))
        .multiplexGlass(in: RoundedRectangle(cornerRadius: theme.sheetRadius))
        .padding(theme.edgeInset)
        #if os(tvOS)
        .onMoveCommand { direction in
            if direction == .left { skip(back: true) }
            if direction == .right { skip(back: false) }
        }
        #endif
    }

    @ViewBuilder private var scrubber: some View {
        let height = CGFloat(MultiplexTokens.Primitive.transportScrubberHeightPx)
        #if os(iOS)
        if let durationMs, !isLive {
            Slider(
                value: Binding(
                    get: { isScrubbing ? scrubFraction : fraction },
                    set: { newValue in
                        let clamped = min(1, max(0, newValue))
                        scrubFraction = clamped
                        if !isScrubbing {
                            onSeek(UInt64((clamped * Double(durationMs)).rounded()))
                        }
                    }
                ),
                in: 0...1,
                onEditingChanged: { editing in
                    if editing {
                        scrubFraction = fraction
                        isScrubbing = true
                    } else if isScrubbing {
                        isScrubbing = false
                        let targetMs = UInt64((min(1, max(0, scrubFraction)) * Double(durationMs)).rounded())
                        onSeek(targetMs)
                    }
                }
            )
            .accessibilityLabel("Playback position")
        }
        #else
        GeometryReader { proxy in
            ZStack(alignment: .leading) {
                Capsule().fill(theme.palette.surface4.color)
                Capsule().fill(theme.palette.accent.color).frame(width: proxy.size.width * CGFloat(fraction))
            }
        }
        .frame(height: height)
        #endif
        if isLive {
            Capsule().fill(theme.palette.live.color).frame(height: height)
        }
    }

    @ViewBuilder private var syncBadge: some View {
        switch sync {
        case .solo:
            EmptyView()
        case .inSync:
            Label("In sync", systemImage: "person.2.fill")
                .font(theme.font(.caption))
                .foregroundStyle(theme.palette.syncActive.color)
        case let .correcting(rate):
            Label(rate >= 1 ? "Catching up" : "Easing back", systemImage: "arrow.triangle.2.circlepath")
                .font(theme.font(.caption))
                .foregroundStyle(theme.palette.warning.color)
        }
    }

    private func skip(back: Bool) {
        guard let durationMs else { return }
        let target = back
            ? (positionMs > Self.skipMs ? positionMs - Self.skipMs : 0)
            : min(durationMs, positionMs + Self.skipMs)
        onSeek(target)
    }

    static func clock(_ ms: UInt64) -> String {
        let total = ms / 1000
        let (hours, minutes, seconds) = (total / 3600, total / 60 % 60, total % 60)
        let mm = minutes < 10 && hours > 0 ? "0\(minutes)" : "\(minutes)"
        let ss = seconds < 10 ? "0\(seconds)" : "\(seconds)"
        return hours > 0 ? "\(hours):\(mm):\(ss)" : "\(mm):\(ss)"
    }
}
#endif
