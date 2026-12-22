#if os(iOS) || os(tvOS)
#if os(iOS)
import AVKit
#endif
import Foundation
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import MultiplexMedia
import SwiftUI

/// Full-screen video with Multiplex transport, quality & track & speed pickers, Picture-in-Picture,
/// sidecar WebVTT/SRT subtitle overlay, Skip Intro/Credits pill, Up Next countdown card, and
/// Watch Together room drawer. Chrome hides on idle and never puts Liquid Glass over HDR frames.
public struct PlayerScreen: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var horizontalSizeClass
    @Environment(\.verticalSizeClass) private var verticalSizeClass
    #endif
    @State private var chromeVisible = true
    @State private var roomDrawer = RoomDrawer.hidden
    @State private var roomInviteVisible = false
    @State private var tracksVisible = false
    @State private var startRoomVisible = false
    @State private var doubleTapIndicator: DoubleTapSkip?

    /// The room panel over the video. The lobby opens by itself while the room waits to start
    /// and closes once playback begins; a panel the viewer opened stays until they close it.
    private enum RoomDrawer {
        case hidden
        case lobby
        case opened
    }

    private enum DoubleTapSkip: Equatable {
        case back
        case forward
    }

    /// Idle time before playback chrome hides. Behavioural, not a motion token.
    static let chromeIdle = Duration.seconds(4)

    public init() {}

    public var body: some View {
        let controller = app.player.controller
        let state = controller.state
        let resolvedDurationMs = state.durationMs ?? app.player.current?.duration.map { UInt64(max(0, $0)) }
        // Live comes from what the item is (a channel or tuned airing), never from a missing duration.
        let isLive = app.player.current?.playable == .live
        let isPlaying = state.status == .playing
        let chromeCanIdle = chromeVisible && isPlaying && roomDrawer == .hidden
        ZStack {
            theme.palette.canvas.color.ignoresSafeArea()
            PlayerSurface(controller: controller)
                .ignoresSafeArea()
                .accessibilityLabel(app.player.current?.title ?? "Video")
                .overlay {
                    if let subtitleText = app.player.activeSubtitleText {
                        videoPictureSubtitleOverlay(text: subtitleText, aspectRatio: resolvedVideoAspectRatio)
                    }
                }
                #if os(iOS)
                .overlay {
                    GeometryReader { proxy in
                        Color.clear
                            .contentShape(Rectangle())
                            .onTapGesture(count: 2) { location in
                                guard !isLive, let duration = resolvedDurationMs, duration > 0 else { return }
                                let isBack = location.x < proxy.size.width / 2
                                let currentMs = controller.state.positionMs
                                let step = MultiplexTransport<EmptyView>.skipMs
                                let target = isBack
                                    ? (currentMs > step ? currentMs - step : 0)
                                    : min(duration, currentMs + step)
                                app.seek(to: target)
                                doubleTapIndicator = isBack ? .back : .forward
                            }
                            .onTapGesture(count: 1) {
                                chromeVisible.toggle()
                            }
                    }
                    .ignoresSafeArea()
                }
                #endif

            if let skipDir = doubleTapIndicator {
                HStack {
                    if skipDir == .forward { Spacer() }
                    Label(skipDir == .back ? "−10s" : "+10s", systemImage: skipDir == .back ? "gobackward.10" : "goforward.10")
                        .font(theme.font(.body).weight(.semibold).monospacedDigit())
                        .foregroundStyle(theme.palette.textPrimary.color)
                        .padding(.horizontal, theme.gap)
                        .padding(.vertical, theme.gap * 0.5)
                        .multiplexGlass(in: Capsule())
                        .padding(.horizontal, theme.edgeInset * 2)
                    if skipDir == .back { Spacer() }
                }
                .allowsHitTesting(false)
                .transition(.opacity)
            }

            if case let .failed(message) = state.status {
                playbackErrorOverlay(message: PlexError.sanitizeUserMessage(message))
            } else if let err = app.player.error {
                playbackErrorOverlay(message: err.userFacingMessage)
            }

            VStack(spacing: 0) {
                if chromeVisible {
                    topChromeOverlay(state: state, controller: controller)
                        .transition(.move(edge: .top).combined(with: .opacity))
                }

                if roomDrawer != .hidden, docksRoomPanel {
                    // Takes the space between the top chrome and the deck, so it never covers the scrubber.
                    roomPanel
                        .padding(.horizontal, theme.edgeInset)
                        .padding(.vertical, theme.gap / 2)
                        .frame(maxHeight: .infinity, alignment: .bottom)
                        .transition(.move(edge: .bottom).combined(with: .opacity))
                } else {
                    Spacer(minLength: 0)
                }

                VStack(alignment: .trailing, spacing: theme.gap / 2) {
                    if app.player.shouldShowUpNext, let next = app.player.upNextEpisode {
                        UpNextCard(
                            episode: next,
                            countdownSeconds: app.player.upNextCountdownSeconds,
                            onPlay: { app.player.playUpNext() },
                            onDismiss: { app.player.dismissUpNext() }
                        )
                        .padding(.horizontal, theme.edgeInset)
                        .transition(.move(edge: .trailing).combined(with: .opacity))
                    }

                    if let marker = app.player.activeMarker {
                        SkipMarkerPill(marker: marker) {
                            app.skipActiveMarker()
                        }
                        .padding(.horizontal, theme.edgeInset)
                        .padding(.bottom, chromeVisible ? 0 : theme.edgeInset)
                        .transition(.move(edge: .bottom).combined(with: .opacity))
                    }

                    if chromeVisible {
                        MultiplexTransport(
                            title: app.player.current?.title ?? "",
                            positionMs: state.positionMs,
                            durationMs: resolvedDurationMs,
                            isLive: isLive,
                            isPlaying: state.status == .playing,
                            playIsProminent: !lobbyShowsStart,
                            sync: app.room.isActive ? app.room.sync : .solo,
                            onTogglePlay: { app.togglePlay() },
                            onSeek: { app.seek(to: $0) }
                        ) {
                            if hasSelectableTracks || (!isLive && app.player.hasMatchingPlaybackServer) {
                                Button {
                                    tracksVisible = true
                                } label: {
                                    MultiplexDeckChipLabel("Subtitles", systemImage: "captions.bubble")
                                }
                                .multiplexPressStyle()
                                .accessibilityLabel("Audio, Subtitles & Quality")
                            }
                            if !isLive && app.player.hasMatchingPlaybackServer {
                                qualityControl
                            }
                            if !app.room.isActive && !isLive {
                                speedControl
                            }
                        }
                        .transition(.move(edge: .bottom).combined(with: .opacity))
                    }
                }
            }
        }
        .overlay(alignment: .trailing) {
            if roomDrawer != .hidden, !docksRoomPanel {
                roomPanel
                    .frame(maxWidth: CGFloat(theme.capabilities.posterWidth) * 1.8)
                    .padding(theme.edgeInset)
                    #if os(tvOS)
                    .focusSection()
                    #endif
                    .transition(.move(edge: .trailing).combined(with: .opacity))
            }
        }
        .multiplexSheet(isPresented: $tracksVisible) {
            TrackPickerSheet(dismiss: { tracksVisible = false })
                .environment(app)
        }
        .multiplexSheet(isPresented: $startRoomVisible) {
            if let item = app.player.current {
                WatchTogetherInviteSheet(item: item, dismiss: { startRoomVisible = false })
                    .environment(app)
            }
        }
        .multiplexSheet(isPresented: $roomInviteVisible) {
            RoomInviteSheet(dismiss: { roomInviteVisible = false })
                .environment(app)
        }
        .environment(\.chromeBackdrop, state.isHDR ? .hdrVideo : .sdrVideo)
        .animation(reduceMotion ? MultiplexMotion.reducedMotionFade() : MultiplexTokens.Motion.lift(for: theme.tier), value: chromeVisible)
        .animation(reduceMotion ? MultiplexMotion.reducedMotionFade() : MultiplexTokens.Motion.lift(for: theme.tier), value: roomDrawer)
        .animation(reduceMotion ? MultiplexMotion.reducedMotionFade() : MultiplexTokens.Motion.lift(for: theme.tier), value: doubleTapIndicator)
        .animation(reduceMotion ? MultiplexMotion.reducedMotionFade() : MultiplexTokens.Motion.lift(for: theme.tier), value: app.player.activeMarker?.id)
        .animation(reduceMotion ? MultiplexMotion.reducedMotionFade() : MultiplexTokens.Motion.lift(for: theme.tier), value: app.player.shouldShowUpNext)
        .task(id: doubleTapIndicator) {
            guard doubleTapIndicator != nil else { return }
            try? await Task.sleep(for: .milliseconds(650))
            if !Task.isCancelled { doubleTapIndicator = nil }
        }
        .onChange(of: app.room.isActive, initial: true) { _, active in
            if !active {
                roomDrawer = .hidden
                roomInviteVisible = false
            } else if !isPlaying {
                roomDrawer = .lobby
            }
        }
        .onChange(of: isPlaying) { _, playing in
            if playing, roomDrawer == .lobby { roomDrawer = .hidden }
        }
        .task(id: chromeCanIdle) {
            // Chrome fades after a few seconds of playback; any interaction brings it back.
            guard chromeCanIdle else { return }
            try? await Task.sleep(for: Self.chromeIdle)
            if !Task.isCancelled && !tracksVisible { chromeVisible = false }
        }
        #if os(iOS)
        .persistentSystemOverlays(.hidden)
        .statusBarHidden(!chromeVisible)
        #else
        .onPlayPauseCommand { app.togglePlay() }
        .onExitCommand {
            // Back closes the room panel first, then the player. The room itself stays open.
            if roomDrawer != .hidden {
                roomDrawer = .hidden
            } else if chromeVisible {
                app.closePlayer()
            } else {
                chromeVisible = true
            }
        }
        .onMoveCommand { _ in chromeVisible = true }
        #endif
    }

    /// Upright iPhones have no room beside the video, so the panel docks between the player's
    /// chrome; every wider layout keeps the trailing drawer.
    private var docksRoomPanel: Bool {
        #if os(iOS)
        return horizontalSizeClass == .compact && verticalSizeClass == .regular
        #else
        return false
        #endif
    }

    /// True while the open room panel offers Start, which then outranks the deck's Play.
    private var lobbyShowsStart: Bool {
        guard roomDrawer != .hidden, case .host = app.roomStartControl else { return false }
        return true
    }

    /// A canvas scrim between the glass and the text keeps the roster legible over bright video.
    private var roomPanel: some View {
        let shape = RoundedRectangle(cornerRadius: theme.sheetRadius)
        return RoomPanel(onInvite: { roomInviteVisible = true })
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(theme.palette.canvas.color.opacity(MultiplexTokens.Primitive.sheetScrimOpacity), in: shape)
            .multiplexGlass(in: shape)
    }

    private func topChromeOverlay(state: PlaybackState, controller: PlaybackController) -> some View {
        let disabledControlOpacity = MultiplexTokens.Primitive.sheetScrimOpacity * 0.75
        let topScrimOpacity = (MultiplexTokens.Primitive.sheetScrimOpacity + MultiplexTokens.Primitive.heroScrimOpacity) / 2
        let titleSpacing = CGFloat(MultiplexTokens.Primitive.transportScrubberHeightPx) * 0.5
        let titleShadowRadius = CGFloat(MultiplexTokens.Focus.glowRadiusPx) * 0.5

        return VStack(alignment: .leading, spacing: theme.gap * 0.85) {
            HStack(spacing: theme.gap * 0.5) {
                Button {
                    app.closePlayer()
                } label: {
                    MultiplexDeckCircleIcon(systemImage: "xmark")
                }
                .multiplexPressStyle()
                .accessibilityLabel("Close")

                #if os(iOS)
                if AVPictureInPictureController.isPictureInPictureSupported() {
                    Button {
                        controller.togglePictureInPicture()
                    } label: {
                        MultiplexDeckCircleIcon(systemImage: state.isPictureInPictureActive ? "pip.exit" : "pip.enter")
                    }
                    .multiplexPressStyle()
                    .accessibilityLabel(state.isPictureInPictureActive ? "Exit Picture in Picture" : "Picture in Picture")
                    .disabled(!state.isPictureInPicturePossible && !state.isPictureInPictureActive)
                    .opacity((!state.isPictureInPicturePossible && !state.isPictureInPictureActive) ? disabledControlOpacity : 1)
                }
                #endif

                Spacer(minLength: 0)

                #if os(iOS)
                MultiplexDeckCircleIcon(systemImage: "airplayvideo")
                    .accessibilityHidden(true)
                    .overlay {
                        AirPlayButton()
                            .accessibilityLabel("AirPlay")
                    }
                #endif

                if app.room.isActive {
                    Button {
                        roomDrawer = roomDrawer == .hidden ? .opened : .hidden
                    } label: {
                        MultiplexDeckCircleIcon(systemImage: "person.2.fill")
                    }
                    .multiplexPressStyle()
                    .accessibilityLabel(WatchTogetherCopy.title)
                } else if app.player.hasMatchingPlaybackServer, app.player.current?.playable == .video {
                    // Solo: start a room for what is playing now, through the friend picker.
                    Button {
                        startRoomVisible = true
                    } label: {
                        MultiplexDeckCircleIcon(systemImage: "person.2.fill")
                    }
                    .multiplexPressStyle()
                    .accessibilityLabel(WatchTogetherCopy.title)
                }
            }

            VStack(alignment: .leading, spacing: titleSpacing) {
                HStack(spacing: theme.gap * 0.5) {
                    if let subtitle = app.player.current?.heroMetadataLine {
                        Text(subtitle)
                            .font(theme.font(.caption).weight(.medium))
                            .foregroundStyle(theme.palette.textSecondary.color)
                            .lineLimit(1)
                    }
                    if app.room.isActive {
                        syncHeaderBadge(app.room.sync)
                    }
                }
                if let title = app.player.current?.title, !title.isEmpty {
                    Text(title)
                        .font(theme.font(.title).weight(.semibold))
                        .foregroundStyle(theme.palette.textPrimary.color)
                        .lineLimit(1)
                        .truncationMode(.tail)
                }
            }
            .shadow(
                color: theme.palette.canvas.color.opacity(MultiplexTokens.Primitive.sheetScrimOpacity),
                radius: titleShadowRadius,
                y: CGFloat(theme.capabilities.minStrokePx)
            )
        }
        .padding(.horizontal, theme.edgeInset)
        .padding(.top, theme.edgeInset)
        .padding(.bottom, theme.gap * 1.5)
        .background(
            LinearGradient(
                colors: [theme.palette.canvas.color.opacity(topScrimOpacity), theme.palette.canvas.color.opacity(0)],
                startPoint: .top,
                endPoint: .bottom
            )
            .ignoresSafeArea(edges: .top)
        )
    }

    @ViewBuilder private func syncHeaderBadge(_ sync: MultiplexSyncState) -> some View {
        switch sync {
        case .solo:
            EmptyView()
        case .inSync:
            Label(WatchTogetherCopy.inSync, systemImage: "person.2.fill")
                .font(theme.font(.caption))
                .foregroundStyle(theme.palette.syncActive.color)
        case let .correcting(rate):
            Label(rate >= 1 ? WatchTogetherCopy.catchingUp : WatchTogetherCopy.easingBack, systemImage: "arrow.triangle.2.circlepath")
                .font(theme.font(.caption))
                .foregroundStyle(theme.palette.warning.color)
        case .reconnecting:
            Label(WatchTogetherCopy.reconnecting, systemImage: "arrow.triangle.2.circlepath")
                .font(theme.font(.caption))
                .foregroundStyle(theme.palette.warning.color)
        case .disconnected:
            Button {
                roomDrawer = .opened
            } label: {
                Label(WatchTogetherCopy.disconnected(reason: nil), systemImage: "wifi.exclamationmark")
                    .font(theme.font(.caption))
                    .foregroundStyle(theme.palette.offline.color)
            }
            .buttonStyle(.plain)
            .accessibilityHint("Opens the room to reconnect or leave")
        }
    }

    private var resolvedVideoAspectRatio: CGFloat {
        if let ratio = app.player.controller.state.videoAspectRatio, ratio > 0 {
            return CGFloat(ratio)
        }
        if let media = app.player.current?.firstPart?.media,
           let w = media.width, let h = media.height, w > 0, h > 0 {
            return CGFloat(w) / CGFloat(h)
        }
        return CGFloat(MultiplexTokens.Primitive.heroBackdrop.ratio)
    }

    /// Positions sidecar subtitles directly inside the active `.resizeAspect` video picture bounds
    /// so portrait videos keep subtitles over the picture instead of down in the bottom control bar.
    private func videoPictureSubtitleOverlay(text: String, aspectRatio: CGFloat) -> some View {
        GeometryReader { proxy in
            let container = proxy.size
            let safeHeight = max(1, container.height)
            let containerAspect = container.width / safeHeight
            let fittedSize: CGSize = aspectRatio > containerAspect
                ? CGSize(width: container.width, height: container.width / aspectRatio)
                : CGSize(width: container.height * aspectRatio, height: container.height)
            let letterboxBottom = max(0, (container.height - fittedSize.height) / 2)
            let chromeClearance: CGFloat = chromeVisible
                ? theme.vh(MultiplexTokens.Primitive.transportBarHeightVh) + theme.edgeInset * 2
                : 0
            let maxInset = max(theme.gap / 2, fittedSize.height * 0.35)
            let bottomInset = min(maxInset, max(theme.gap / 2, chromeClearance - letterboxBottom))

            VStack {
                Spacer(minLength: 0)
                Text(text)
                    .font(theme.font(.body))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .multilineTextAlignment(.center)
                    .padding(.horizontal, theme.gap)
                    .padding(.vertical, theme.gap / 3)
                    .background(
                        theme.palette.canvas.color.opacity(MultiplexTokens.Primitive.sheetScrimOpacity),
                        in: RoundedRectangle(cornerRadius: theme.tileRadius)
                    )
                    .padding(.horizontal, theme.edgeInset)
                    .padding(.bottom, bottomInset)
            }
            .frame(width: fittedSize.width, height: fittedSize.height)
            .position(x: container.width / 2, y: container.height / 2)
        }
        .ignoresSafeArea()
        .allowsHitTesting(false)
    }

    private func playbackErrorOverlay(message: String) -> some View {
        VStack(spacing: theme.gap) {
            Image(systemName: "exclamationmark.triangle.fill")
                .font(theme.font(.display))
                .foregroundStyle(theme.palette.warning.color)
            Text(message)
                .font(theme.font(.body))
                .foregroundStyle(theme.palette.textPrimary.color)
                .multilineTextAlignment(.center)
            HStack(spacing: theme.gap / 2) {
                Button("Retry", systemImage: "arrow.clockwise") {
                    app.player.retryCurrent()
                }
                .multiplexGlassButton(prominent: true)
                if app.player.hasMatchingPlaybackServer {
                    Menu {
                        ForEach(PlaybackQuality.allCases) { option in
                            Button(option.label) {
                                app.player.setQuality(option)
                            }
                        }
                    } label: {
                        Label("Pick Quality", systemImage: "slider.horizontal.3")
                    }
                    .multiplexGlassButton()
                }
                Button("Close", role: .cancel) {
                    app.closePlayer()
                }
                .multiplexGlassButton()
            }
        }
        .padding(theme.edgeInset)
        .multiplexGlass(in: RoundedRectangle(cornerRadius: theme.sheetRadius))
        .padding(theme.edgeInset)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
    }

    private var hasSelectableTracks: Bool {
        let state = app.player.controller.state
        if !state.audioTracks.isEmpty || !state.subtitleTracks.isEmpty { return true }
        guard let item = app.player.current else { return false }
        return !item.audioStreams.isEmpty || !item.subtitleStreams.isEmpty
    }

    private var qualityControl: some View {
        Menu {
            ForEach(PlaybackQuality.allCases) { option in
                Button {
                    app.player.setQuality(option)
                } label: {
                    if option == app.player.quality {
                        Label(option.label, systemImage: "checkmark")
                    } else {
                        Text(option.label)
                    }
                }
            }
        } label: {
            MultiplexDeckChipLabel(app.player.quality.shortLabel, systemImage: "slider.horizontal.3")
        }
        .buttonStyle(.plain)
        .accessibilityLabel("Video quality \(app.player.quality.label)")
    }

    private var speedControl: some View {
        Menu {
            ForEach(PlayerModel.availableSpeeds, id: \.self) { speed in
                Button {
                    app.player.setPlaybackSpeed(speed)
                } label: {
                    if speed == app.player.playbackSpeed {
                        Label(Self.speedLabel(speed), systemImage: "checkmark")
                    } else {
                        Text(Self.speedLabel(speed))
                    }
                }
            }
        } label: {
            MultiplexDeckChipLabel(Self.speedLabel(app.player.playbackSpeed), systemImage: "gauge.with.needle")
        }
        .buttonStyle(.plain)
        .accessibilityLabel("Playback speed \(Self.speedLabel(app.player.playbackSpeed))")
    }

    static func speedLabel(_ speed: Double) -> String {
        if speed.rounded() == speed {
            return "\(Int(speed))×"
        }
        return "\(speed)×"
    }
}

private struct SkipMarkerPill: View {
    let marker: MediaMarker
    let action: () -> Void
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        Button(action: action) {
            Label(marker.kind == .credits ? "Skip Credits" : "Skip Intro", systemImage: "forward.end.fill")
                .font(theme.font(.caption).weight(.semibold))
                .foregroundStyle(theme.palette.textPrimary.color)
                .padding(.horizontal, theme.gap)
                .padding(.vertical, theme.gap / 2)
                .multiplexGlass(in: Capsule(), interactive: true)
        }
        .multiplexPressStyle()
    }
}

private struct UpNextCard: View {
    let episode: MediaItem
    let countdownSeconds: Int?
    let onPlay: () -> Void
    let onDismiss: () -> Void
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale

    var body: some View {
        let aspect = MultiplexTokens.Primitive.tileStill
        let thumbWidth = theme.posterWidth * 0.9
        HStack(spacing: theme.gap / 2) {
            AsyncImage(
                url: app.artwork(
                    episode.thumb ?? episode.art ?? episode.grandparentArt,
                    width: thumbWidth * displayScale,
                    aspect: aspect
                )
            ) { image in
                image.resizable().scaledToFill()
            } placeholder: {
                theme.palette.surface3.color
            }
            .frame(width: thumbWidth, height: thumbWidth / CGFloat(aspect.ratio))
            .clipShape(RoundedRectangle(cornerRadius: theme.tileRadius))

            VStack(alignment: .leading, spacing: theme.gap / 4) {
                Text(headerText)
                    .font(theme.font(.overline).monospacedDigit())
                    .foregroundStyle(theme.palette.textSecondary.color)
                Text(episodeTitle)
                    .font(theme.font(.caption))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .lineLimit(2)
                HStack(spacing: theme.gap / 2) {
                    Button("Play Now", systemImage: "play.fill", action: onPlay)
                        .multiplexGlassButton(prominent: true)
                    Button("Dismiss", systemImage: "xmark", action: onDismiss)
                        .labelStyle(.iconOnly)
                        .multiplexGlassButton(shape: .circle)
                }
                .font(theme.font(.caption))
            }
        }
        .padding(theme.gap / 2)
        .multiplexGlass(in: RoundedRectangle(cornerRadius: theme.sheetRadius), interactive: true)
        .frame(maxWidth: theme.posterWidth * 3)
    }

    private var headerText: String {
        if let seconds = countdownSeconds {
            return "Up Next in \(seconds)s"
        }
        return "Up Next"
    }

    private var episodeTitle: String {
        guard let code = episode.episodeCode else { return episode.title }
        return "\(code) \(episode.title)"
    }
}

private struct TrackPickerSheet: View {
    let dismiss: () -> Void
    @Environment(AppModel.self) private var app

    var body: some View {
        let state = app.player.controller.state
        let plexAudio = app.player.current?.audioStreams ?? []
        let plexSubtitles = app.player.current?.subtitleStreams ?? []
        let audioRows = MediaStream.trackPresentations(for: plexAudio)
        let subtitleRows = MediaStream.trackPresentations(for: plexSubtitles)
        let usesPlexStreams = app.player.hasMatchingPlaybackServer && (!plexAudio.isEmpty || !plexSubtitles.isEmpty)
        let isLive = app.player.current?.playable == .live

        NavigationStack {
            List {
                if !isLive && app.player.hasMatchingPlaybackServer {
                    Section("Video Quality") {
                        ForEach(PlaybackQuality.allCases) { option in
                            MultiplexSheetRow(
                                title: option.label,
                                selected: app.player.quality == option
                            ) {
                                app.player.setQuality(option)
                                dismiss()
                            }
                        }
                    }
                }

                if usesPlexStreams ? !plexAudio.isEmpty : !state.audioTracks.isEmpty {
                    Section("Audio") {
                        if usesPlexStreams, !plexAudio.isEmpty {
                            ForEach(plexAudio) { stream in
                                let row = audioRows[stream.id] ?? MediaStream.TrackPresentation(title: stream.label)
                                MultiplexSheetRow(
                                    title: row.title,
                                    subtitle: row.detail,
                                    selected: app.player.selectedPlexAudioID == stream.id
                                ) {
                                    app.player.selectPlexAudioStream(stream.id)
                                    dismiss()
                                }
                            }
                        } else {
                            ForEach(state.audioTracks) { track in
                                MultiplexSheetRow(
                                    title: track.displayName,
                                    selected: track.isSelected
                                ) {
                                    app.player.selectAVAudioTrack(id: track.id)
                                }
                            }
                        }
                    }
                }

                if usesPlexStreams ? !plexSubtitles.isEmpty : !state.subtitleTracks.isEmpty {
                    Section("Subtitles") {
                        if usesPlexStreams, !plexSubtitles.isEmpty {
                            MultiplexSheetRow(
                                title: "Off",
                                selected: app.player.selectedPlexSubtitleID == nil
                            ) {
                                app.player.selectPlexSubtitleStream(nil)
                                dismiss()
                            }
                            ForEach(plexSubtitles) { stream in
                                let row = subtitleRows[stream.id] ?? MediaStream.TrackPresentation(title: stream.label)
                                MultiplexSheetRow(
                                    title: row.title,
                                    subtitle: row.detail,
                                    selected: app.player.selectedPlexSubtitleID == stream.id
                                ) {
                                    app.player.selectPlexSubtitleStream(stream.id)
                                    dismiss()
                                }
                            }
                        } else {
                            let noneSelected = !state.subtitleTracks.contains(where: \.isSelected)
                            MultiplexSheetRow(
                                title: "Off",
                                selected: noneSelected
                            ) {
                                app.player.selectAVSubtitleTrack(id: nil)
                            }
                            ForEach(state.subtitleTracks) { track in
                                MultiplexSheetRow(
                                    title: track.displayName,
                                    selected: track.isSelected
                                ) {
                                    app.player.selectAVSubtitleTrack(id: track.id)
                                }
                            }
                        }
                    }
                }
            }
            .navigationTitle("Playback Settings")
            .toolbar {
                ToolbarItem(placement: .confirmationAction) {
                    Button("Done", action: dismiss)
                }
            }
        }
    }
}

/// Friends picker for Watch Together room creation (never asks for raw numeric user IDs).
public struct WatchTogetherInviteSheet: View {
    let item: MediaItem
    let dismiss: () -> Void
    @Environment(AppModel.self) private var app

    public init(item: MediaItem, dismiss: @escaping () -> Void) {
        self.item = item
        self.dismiss = dismiss
    }

    public var body: some View {
        FriendPickerSheet(
            heading: item.title,
            confirmLabel: { WatchTogetherCopy.startRoom(inviting: $0) },
            allowsEmptySelection: true,
            dismiss: dismiss
        ) { invited in
            Task { await app.room.start(watching: item, invite: invited) }
        }
    }
}

/// In-room picker: invites Plex friends to the active room (`POST /rooms/{id}/invite`).
struct RoomInviteSheet: View {
    let dismiss: () -> Void
    @Environment(AppModel.self) private var app

    var body: some View {
        FriendPickerSheet(
            heading: app.room.room?.title,
            confirmLabel: { WatchTogetherCopy.sendInvites(count: $0) },
            allowsEmptySelection: false,
            dismiss: dismiss
        ) { invited in
            Task { await app.room.invite(invited) }
        }
    }
}

/// Multi-select list of the account's Plex friends.
private struct FriendPickerSheet: View {
    let heading: String?
    let confirmLabel: (Int) -> String
    let allowsEmptySelection: Bool
    let dismiss: () -> Void
    let onConfirm: ([Int]) -> Void
    @State private var selectedIDs: Set<Int> = []
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    init(
        heading: String?,
        confirmLabel: @escaping (Int) -> String,
        allowsEmptySelection: Bool,
        dismiss: @escaping () -> Void,
        onConfirm: @escaping ([Int]) -> Void
    ) {
        self.heading = heading
        self.confirmLabel = confirmLabel
        self.allowsEmptySelection = allowsEmptySelection
        self.dismiss = dismiss
        self.onConfirm = onConfirm
    }

    var body: some View {
        NavigationStack {
            List {
                if let heading, !heading.isEmpty {
                    Section("Watching") {
                        Text(heading)
                            .font(theme.font(.body))
                            .lineLimit(2)
                    }
                }
                Section(WatchTogetherCopy.inviteFriends) {
                    if app.friends.isEmpty {
                        Text(WatchTogetherCopy.noFriends)
                            .font(theme.font(.caption))
                            .foregroundStyle(theme.palette.textSecondary.color)
                    } else {
                        ForEach(app.friends) { friend in
                            friendRow(friend)
                        }
                    }
                }
            }
            .navigationTitle(WatchTogetherCopy.title)
            #if os(iOS)
            .navigationBarTitleDisplayMode(.inline)
            #endif
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button("Cancel", action: dismiss)
                }
                ToolbarItem(placement: .confirmationAction) {
                    confirmButton
                }
            }
        }
    }

    private var confirmButton: some View {
        let isDisabled = !allowsEmptySelection && selectedIDs.isEmpty
        return Button {
            let invited = selectedIDs.sorted()
            dismiss()
            onConfirm(invited)
        } label: {
            Text(confirmLabel(selectedIDs.count))
                #if os(iOS)
                .foregroundStyle(isDisabled ? theme.palette.textTertiary.color : theme.palette.onAccent.color)
                #endif
        }
        #if os(iOS)
        .buttonStyle(.glassProminent)
        .tint(theme.palette.accent.color)
        #endif
        .disabled(isDisabled)
    }

    private func friendRow(_ friend: PlexFriend) -> some View {
        let isSelected = selectedIDs.contains(friend.id)
        return Button {
            if isSelected {
                selectedIDs.remove(friend.id)
            } else {
                selectedIDs.insert(friend.id)
            }
        } label: {
            HStack {
                VStack(alignment: .leading, spacing: theme.gap / 4) {
                    Text(friend.displayName)
                        .font(theme.font(.body))
                        .foregroundStyle(theme.palette.textPrimary.color)
                    if let username = friend.username, username != friend.displayName {
                        Text("@\(username)")
                            .font(theme.font(.caption))
                            .foregroundStyle(theme.palette.textSecondary.color)
                    }
                }
                Spacer()
                if isSelected {
                    Image(systemName: "checkmark.circle.fill")
                        .foregroundStyle(theme.palette.accent.color)
                } else {
                    Image(systemName: "circle")
                        .foregroundStyle(theme.palette.textTertiary.color)
                }
            }
            .contentShape(Rectangle())
        }
        .multiplexPressStyle()
        .accessibilityAddTraits(isSelected ? .isSelected : [])
    }
}

/// Active Watch Together room: SyncPlay status, roster with automatic buffer readiness, host
/// Start, Plex friend invites, reconnect after a drop, and leave. The host presents the friend
/// picker, so it survives the panel closing when playback starts.
struct RoomPanel: View {
    let onInvite: () -> Void
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        if app.room.room != nil {
            // No title: the player's header already names what is playing.
            MultiplexRoom(
                title: nil,
                sync: app.room.sync,
                seats: app.room.seats,
                notice: app.room.inviteConfirmation,
                isActive: app.room.isActive,
                startControl: app.roomStartControl,
                onInvite: onInvite,
                onReconnect: { Task { await app.room.reconnect() } },
                onLeave: { app.room.leave() }
            )
        } else {
            VStack(alignment: .leading, spacing: theme.gap / 2) {
                Text(WatchTogetherCopy.title)
                    .font(theme.font(.title))
                    .foregroundStyle(theme.palette.textPrimary.color)
                Text(WatchTogetherCopy.noRooms)
                    .font(theme.font(.caption))
                    .foregroundStyle(theme.palette.textSecondary.color)
            }
            .padding(theme.gap)
        }
    }
}

private extension AppModel {
    /// Start shows while the room is paused: enabled for the host once everyone is ready,
    /// a waiting hint for guests.
    var roomStartControl: MultiplexRoom.StartControl {
        guard room.link == .connected, player.controller.state.status != .playing else { return .hidden }
        guard room.isHost else { return .waitingForHost }
        return .host(enabled: room.canStart, start: { self.room.startForEveryone() })
    }
}

/// Compact now-playing bar for music: artwork, title, play/pause and next.
public struct MiniPlayer: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale

    public init() {}

    public var body: some View {
        let height = theme.vh(MultiplexTokens.Primitive.miniPlayerHeightVh)
        if case let .music(track) = app.player.presentation {
            let state = app.player.controller.state
            HStack(spacing: theme.gap / 2) {
                AsyncImage(url: app.artwork(track.thumb, width: height * displayScale, aspect: MultiplexTokens.Primitive.miniPlayerArtwork)) { image in
                    image.resizable().scaledToFill()
                } placeholder: {
                    theme.palette.surface3.color
                }
                .frame(width: height * CGFloat(MultiplexTokens.Primitive.miniPlayerArtwork.ratio), height: height)
                .clipShape(RoundedRectangle(cornerRadius: theme.tileRadius))
                VStack(alignment: .leading) {
                    Text(track.title).font(theme.font(.body)).lineLimit(1)
                    Text(track.grandparentTitle ?? track.parentTitle ?? "")
                        .font(theme.font(.caption))
                        .foregroundStyle(theme.palette.textSecondary.color)
                        .lineLimit(1)
                }
                Spacer(minLength: 0)
                Button(state.status == .playing ? "Pause" : "Play", systemImage: state.status == .playing ? "pause.fill" : "play.fill") { app.togglePlay() }
                    .multiplexPressStyle()
                Button("Next", systemImage: "forward.fill") { app.player.next() }
                    .multiplexPressStyle()
                Button("Repeat", systemImage: repeatSymbol) { app.player.cycleRepeat() }
                    .multiplexPressStyle()
            }
            .labelStyle(.iconOnly)
            .padding(.horizontal, theme.gap / 2)
            .frame(height: height)
            .task(id: state.positionMs / 1000) { app.player.publishNowPlaying() }
        }
    }

    private var repeatSymbol: String {
        switch app.player.queue?.repeatMode {
        case .one: "repeat.1"
        case .all: "repeat"
        case .off, nil: "arrow.forward"
        }
    }
}
#endif
