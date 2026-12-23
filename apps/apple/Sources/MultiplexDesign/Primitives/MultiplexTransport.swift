#if os(tvOS)
import MultiplexDesignTokens
import SwiftUI

/// Apple TV's player deck over the foot of the picture on a canvas scrim: scrubber with elapsed and
/// remaining time, Play/Pause between the 10-second skips, and a row of control capsules. Each
/// control is its own glass island (withdrawn over HDR via `chromeBackdrop`).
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
    @Environment(\.multiplexTheme) private var theme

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

    private var fraction: Double {
        guard let durationMs, durationMs > 0 else { return 0 }
        return min(1, Double(positionMs) / Double(durationMs))
    }

    private var remainingMs: UInt64 {
        guard let durationMs, durationMs > positionMs else { return 0 }
        return durationMs - positionMs
    }

    public var body: some View {
        let glowRadius = CGFloat(MultiplexTokens.Focus.glowRadiusPx)
        let playSize: CGFloat = max(theme.size(.display) * 1.1, glowRadius * 5)
        let sideSize: CGFloat = max(theme.size(.title) * 1.5, glowRadius * 4)
        let sectionGap: CGFloat = theme.gap * 0.7

        VStack(spacing: sectionGap) {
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
        .padding(.horizontal, theme.edgeInset)
        .padding(.top, theme.gap * 1.5)
        .padding(.bottom, theme.edgeInset)
        .background { footScrim }
        .onMoveCommand { direction in
            if direction == .left { skip(back: true) }
            if direction == .right { skip(back: false) }
        }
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
                    Text(PlaybackClock.text(positionMs))
                        .font(theme.font(.caption).monospacedDigit())
                        .foregroundStyle(theme.palette.textSecondary.color)
                    Spacer()
                    Text(remainingMs > 0 ? "−\(PlaybackClock.text(remainingMs))" : PlaybackClock.text(0))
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
        let thumbSize = trackHeight * 3.5
        let trackScrimOpacity = MultiplexTokens.Primitive.sheetScrimOpacity * 0.4
        let thumbShadowOpacity = MultiplexTokens.Primitive.sheetScrimOpacity * 0.75

        if let durationMs, durationMs > 0, !isLive {
            GeometryReader { proxy in
                let width = max(1, proxy.size.width)
                let progress = CGFloat(min(1, max(0, fraction)))
                let fillWidth = max(0, min(width, width * progress))
                let thumbX = min(max(thumbSize / 2, fillWidth), width - thumbSize / 2)

                ZStack(alignment: .leading) {
                    Capsule()
                        .fill(theme.palette.textPrimary.color.opacity(trackScrimOpacity))
                        .frame(height: trackHeight)
                    Capsule()
                        .fill(theme.palette.accent.color)
                        .frame(width: fillWidth, height: trackHeight)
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
            }
            .frame(height: glowRadius * 3)
            .accessibilityElement(children: .ignore)
            .accessibilityLabel("Playback position")
            .accessibilityValue("\(PlaybackClock.text(positionMs)) of \(PlaybackClock.text(durationMs))")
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
        onSeek(PlaybackClock.skipped(from: positionMs, back: back, durationMs: durationMs))
    }
}

/// Evenly sized Liquid Glass deck capsule (icon + crisp label) for secondary player actions.
public struct MultiplexDeckChipLabel: View {
    let title: String
    let systemImage: String
    @Environment(\.multiplexTheme) private var theme

    public init(_ title: String, systemImage: String) {
        self.title = title
        self.systemImage = systemImage
    }

    private var height: CGFloat {
        let glowRadius = CGFloat(MultiplexTokens.Focus.glowRadiusPx)
        return max(theme.size(.body) * 2, glowRadius * 4)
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
#endif
