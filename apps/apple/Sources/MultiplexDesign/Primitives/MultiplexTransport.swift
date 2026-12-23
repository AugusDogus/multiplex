#if os(iOS) || os(tvOS)
import MultiplexDesignTokens
import SwiftUI

/// Watch Together sync indicator shown in the transport header.
public enum MultiplexSyncState: Sendable, Equatable {
    case solo
    case inSync
    case correcting(rate: Double)
    /// The SyncPlay socket dropped and is being re-opened.
    case reconnecting
    /// The SyncPlay socket dropped; the room is no longer in sync until reconnected.
    case disconnected
}

/// Cinema player deck inspired by Crucible's docked/floating Liquid Glass layout:
/// - In portrait (docked below the video), controls float directly on the pure-black canvas with
///   no enclosing box: sleek custom scrubber with elapsed / remaining digits, a prominent white
///   Play/Pause hero circle flanked by Liquid Glass ±10s circles, and an equal-width row of Liquid
///   Glass control capsules.
/// - In landscape (compact height) and on tvOS, the same controls condense and float over the foot
///   of the picture on a canvas scrim. Each control is its own glass island (withdrawn over HDR via
///   `chromeBackdrop`), so no glass panel wraps them.
public struct MultiplexTransport<Accessory: View>: View {
    public typealias SyncState = MultiplexSyncState

    let title: String
    let positionMs: UInt64
    let durationMs: UInt64?
    let isLive: Bool
    let isPlaying: Bool
    let playIsProminent: Bool
    let sync: SyncState
    let onTogglePlay: () -> Void
    let onSeek: (UInt64) -> Void
    let accessory: Accessory
    @State private var isScrubbing = false
    @State private var scrubFraction: Double = 0
    @Environment(\.multiplexTheme) private var theme
    #if os(iOS)
    @Environment(\.verticalSizeClass) private var verticalSizeClass
    #endif

    /// Skip interval for the back/forward buttons and tvOS left/right presses.
    public static var skipMs: UInt64 { 10_000 }

    /// - Parameter playIsProminent: `false` quiets Play to a glass circle like its neighbours, for
    ///   while a room lobby's Start is the primary action.
    public init(
        title: String = "",
        positionMs: UInt64,
        durationMs: UInt64?,
        isLive: Bool = false,
        isPlaying: Bool,
        playIsProminent: Bool = true,
        sync: SyncState = .solo,
        onTogglePlay: @escaping () -> Void,
        onSeek: @escaping (UInt64) -> Void,
        @ViewBuilder accessory: () -> Accessory
    ) {
        self.title = title
        self.positionMs = positionMs
        self.durationMs = durationMs
        self.isLive = isLive
        self.isPlaying = isPlaying
        self.playIsProminent = playIsProminent
        self.sync = sync
        self.onTogglePlay = onTogglePlay
        self.onSeek = onSeek
        self.accessory = accessory()
    }

    private var isFloating: Bool {
        #if os(iOS)
        return verticalSizeClass == .compact
        #else
        return true
        #endif
    }

    private var fraction: Double {
        guard let durationMs, durationMs > 0 else { return 0 }
        return min(1, Double(positionMs) / Double(durationMs))
    }

    private var displayedFraction: Double {
        isScrubbing ? scrubFraction : fraction
    }

    private var displayedPositionMs: UInt64 {
        guard isScrubbing, let durationMs, durationMs > 0 else { return positionMs }
        return UInt64((min(1, max(0, scrubFraction)) * Double(durationMs)).rounded())
    }

    private var remainingMs: UInt64 {
        guard let durationMs, durationMs > displayedPositionMs else { return 0 }
        return durationMs - displayedPositionMs
    }

    public var body: some View {
        let glowRadius = CGFloat(MultiplexTokens.Focus.glowRadiusPx)
        let playSize: CGFloat = isFloating
            ? max(theme.size(.display) * 1.1, glowRadius * 5)
            : max(theme.size(.display) * 1.35, glowRadius * 6)
        let sideSize: CGFloat = isFloating
            ? max(theme.size(.title) * 1.5, glowRadius * 4)
            : max(theme.size(.title) * 1.75, theme.tileRadius * 7)
        let sectionGap: CGFloat = isFloating ? theme.gap * 0.7 : theme.gap * 1.35

        let deckContent = VStack(spacing: sectionGap) {
            scrubberBlock
            transportTrio(playSize: playSize, sideSize: sideSize)
            HStack(spacing: theme.gap * 0.6) {
                accessory
            }
            .frame(maxWidth: .infinity)
        }
        .multiplexGlassGroup()
        .frame(maxWidth: CGFloat(theme.capabilities.posterWidth) * 3.1)
        .frame(maxWidth: .infinity)

        Group {
            if isFloating {
                deckContent
                    .padding(.horizontal, theme.edgeInset)
                    .padding(.top, theme.gap * 1.5)
                    .padding(.bottom, theme.edgeInset)
                    .background { footScrim }
            } else {
                // Docked portrait deck: open pure-black cinema theater canvas with NO enclosing card.
                deckContent
                    .padding(.horizontal, theme.edgeInset)
                    .padding(.top, theme.gap * 0.5)
                    .padding(.bottom, theme.edgeInset)
            }
        }
        #if os(tvOS)
        .onMoveCommand { direction in
            if direction == .left { skip(back: true) }
            if direction == .right { skip(back: false) }
        }
        #endif
    }

    /// Mirrors the player's top scrim so the scrubber and times stay legible over bright video.
    private var footScrim: some View {
        let canvas = theme.palette.canvas.color
        let opacity = (MultiplexTokens.Primitive.sheetScrimOpacity + MultiplexTokens.Primitive.heroScrimOpacity) / 2
        return LinearGradient(
            colors: [canvas.opacity(0), canvas.opacity(opacity)],
            startPoint: .top,
            endPoint: .bottom
        )
        .ignoresSafeArea()
        .allowsHitTesting(false)
    }

    private var scrubberBlock: some View {
        VStack(spacing: theme.gap * 0.25) {
            cinemaScrubber
            HStack {
                if isLive {
                    Label("LIVE", systemImage: "dot.radiowaves.left.and.right")
                        .font(theme.font(.caption).monospacedDigit())
                        .foregroundStyle(theme.palette.live.color)
                    Spacer()
                } else {
                    Text(Self.clock(displayedPositionMs))
                        .font(theme.font(.caption).monospacedDigit())
                        .foregroundStyle(theme.palette.textSecondary.color)
                    Spacer()
                    Text(remainingMs > 0 ? "−\(Self.clock(remainingMs))" : Self.clock(0))
                        .font(theme.font(.caption).monospacedDigit())
                        .foregroundStyle(theme.palette.textSecondary.color)
                }
            }
            .lineLimit(1)
        }
    }

    @ViewBuilder private var cinemaScrubber: some View {
        let trackHeight = CGFloat(MultiplexTokens.Primitive.transportScrubberHeightPx)
        let glowRadius = CGFloat(MultiplexTokens.Focus.glowRadiusPx)
        let thumbIdle = trackHeight * 3.5
        let thumbActive = trackHeight * 4.5
        let thumbSize = isScrubbing ? thumbActive : thumbIdle
        let trackScrimOpacity = MultiplexTokens.Primitive.sheetScrimOpacity * 0.4
        let thumbShadowOpacity = MultiplexTokens.Primitive.sheetScrimOpacity * 0.75

        if let durationMs, durationMs > 0, !isLive {
            GeometryReader { proxy in
                let width = max(1, proxy.size.width)
                let progress = CGFloat(min(1, max(0, displayedFraction)))
                let fillWidth = max(0, min(width, width * progress))
                let thumbX = min(max(thumbSize / 2, fillWidth), width - thumbSize / 2)

                ZStack(alignment: .leading) {
                    Capsule()
                        .fill(theme.palette.textPrimary.color.opacity(trackScrimOpacity))
                        .frame(height: isScrubbing ? trackHeight * 1.25 : trackHeight)
                    Capsule()
                        .fill(theme.palette.accent.color)
                        .frame(width: fillWidth, height: isScrubbing ? trackHeight * 1.25 : trackHeight)
                    Circle()
                        .fill(theme.palette.accent.color)
                        .frame(width: thumbSize, height: thumbSize)
                        .shadow(
                            color: theme.palette.canvas.color.opacity(thumbShadowOpacity),
                            radius: trackHeight,
                            y: CGFloat(theme.capabilities.minStrokePx)
                        )
                        .position(x: thumbX, y: proxy.size.height / 2)
                }
                .contentShape(Rectangle())
                #if os(iOS)
                .gesture(
                    DragGesture(minimumDistance: 0)
                        .onChanged { value in
                            let clamped = min(1, max(0, Double(value.location.x / width)))
                            scrubFraction = clamped
                            isScrubbing = true
                        }
                        .onEnded { value in
                            let clamped = min(1, max(0, Double(value.location.x / width)))
                            scrubFraction = clamped
                            isScrubbing = false
                            let targetMs = UInt64((clamped * Double(durationMs)).rounded())
                            onSeek(targetMs)
                        }
                )
                #endif
            }
            .frame(height: glowRadius * 3)
            .accessibilityElement(children: .ignore)
            .accessibilityLabel("Playback position")
            .accessibilityValue("\(Self.clock(displayedPositionMs)) of \(Self.clock(durationMs))")
            .accessibilityAdjustableAction { direction in
                switch direction {
                case .increment: skip(back: false)
                case .decrement: skip(back: true)
                @unknown default: break
                }
            }
        } else {
            Capsule()
                .fill(isLive ? theme.palette.live.color : theme.palette.surface4.color)
                .frame(height: trackHeight)
                .padding(.vertical, theme.gap * 0.5)
        }
    }

    private func transportTrio(playSize: CGFloat, sideSize: CGFloat) -> some View {
        let sideIconSize = sideSize * 0.375
        let disabledOpacity = MultiplexTokens.Focus.glowColor.alpha

        return HStack(spacing: theme.gap * 1.4) {
            Button { skip(back: true) } label: {
                Image(systemName: "gobackward.10")
                    .font(.system(size: sideIconSize, weight: .semibold))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .frame(width: sideSize, height: sideSize)
                    .multiplexGlass(in: Circle(), interactive: true)
            }
            .multiplexPressStyle()
            .accessibilityLabel("Back 10 seconds")
            .disabled(isLive)
            .opacity(isLive ? disabledOpacity : 1)

            Button(action: onTogglePlay) {
                playIcon(playSize: playSize, sideSize: sideSize)
                    // The quiet circle keeps the prominent one's footprint, so the deck never shifts.
                    .frame(width: playSize, height: playSize)
                    .contentShape(Circle())
            }
            .multiplexPressStyle()
            .accessibilityLabel(isPlaying ? "Pause" : "Play")

            Button { skip(back: false) } label: {
                Image(systemName: "goforward.10")
                    .font(.system(size: sideIconSize, weight: .semibold))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .frame(width: sideSize, height: sideSize)
                    .multiplexGlass(in: Circle(), interactive: true)
            }
            .multiplexPressStyle()
            .accessibilityLabel("Forward 10 seconds")
            .disabled(isLive)
            .opacity(isLive ? disabledOpacity : 1)
        }
    }

    @ViewBuilder private func playIcon(playSize: CGFloat, sideSize: CGFloat) -> some View {
        let symbol = Image(systemName: isPlaying ? "pause.fill" : "play.fill")
        if playIsProminent {
            symbol
                .font(.system(size: playSize * 0.425, weight: .semibold))
                .foregroundStyle(theme.palette.onAccent.color)
                .frame(width: playSize, height: playSize)
                .background {
                    // The shadow belongs to the disc: on the whole icon it halos the glyph too.
                    Circle()
                        .fill(theme.palette.accent.color)
                        .shadow(
                            color: theme.palette.canvas.color.opacity(MultiplexTokens.Focus.glowColor.alpha),
                            radius: theme.tileRadius,
                            y: CGFloat(MultiplexTokens.Primitive.transportScrubberHeightPx) * 0.5
                        )
                }
        } else {
            symbol
                .font(.system(size: sideSize * 0.375, weight: .semibold))
                .foregroundStyle(theme.palette.textPrimary.color)
                .frame(width: sideSize, height: sideSize)
                .multiplexGlass(in: Circle(), interactive: true)
        }
    }

    private func skip(back: Bool) {
        guard let durationMs else { return }
        let target = back
            ? (positionMs > Self.skipMs ? positionMs - Self.skipMs : 0)
            : min(durationMs, positionMs + Self.skipMs)
        onSeek(target)
    }

    public static func clock(_ ms: UInt64) -> String {
        let total = ms / 1000
        let (hours, minutes, seconds) = (total / 3600, total / 60 % 60, total % 60)
        let mm = minutes < 10 && hours > 0 ? "0\(minutes)" : "\(minutes)"
        let ss = seconds < 10 ? "0\(seconds)" : "\(seconds)"
        return hours > 0 ? "\(hours):\(mm):\(ss)" : "\(mm):\(ss)"
    }
}

/// Evenly sized Liquid Glass deck capsule (icon + crisp label) for secondary player actions.
public struct MultiplexDeckChipLabel: View {
    let title: String
    let systemImage: String
    @Environment(\.multiplexTheme) private var theme
    #if os(iOS)
    @Environment(\.verticalSizeClass) private var verticalSizeClass
    #endif

    public init(_ title: String, systemImage: String) {
        self.title = title
        self.systemImage = systemImage
    }

    private var height: CGFloat {
        let glowRadius = CGFloat(MultiplexTokens.Focus.glowRadiusPx)
        #if os(iOS)
        return verticalSizeClass == .compact
            ? max(theme.size(.body) * 1.75, glowRadius * 3.5)
            : max(theme.size(.body) * 2, glowRadius * 4)
        #else
        return max(theme.size(.body) * 2, glowRadius * 4)
        #endif
    }

    public var body: some View {
        let iconSize = max(theme.size(.overline), CGFloat(MultiplexTokens.Focus.glowRadiusPx) * 1.25)
        let spacing = CGFloat(MultiplexTokens.Primitive.transportScrubberHeightPx) * 1.5
        HStack(spacing: spacing) {
            Image(systemName: systemImage)
                .font(.system(size: iconSize, weight: .semibold))
            Text(title)
                .font(theme.font(.caption).weight(.semibold).monospacedDigit())
                .lineLimit(1)
                .minimumScaleFactor(0.85)
        }
        .foregroundStyle(theme.palette.textPrimary.color)
        .padding(.horizontal, theme.gap * 0.6)
        .frame(maxWidth: .infinity, minHeight: height)
        .multiplexGlass(in: Capsule(), interactive: true)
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
