#if os(iOS)
import AVKit
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import MultiplexMedia
import SwiftUI

/// Full-screen video. A tap shows large centre controls, the title over the picture and an
/// edge-to-edge scrubber; a double tap skips 10 seconds; holding plays at double speed; swiping
/// down keeps the video going in the mini player. iPhones play in landscape.
public struct PlayerScreen: View {
    @Environment(\.multiplexTheme) private var theme

    public init() {}

    public var body: some View {
        PlayerContent()
            .environment(\.multiplexTheme, theme.forPlayer)
            .preferredColorScheme(.dark)
            .onAppear { PlayerOrientation.setInPlayer(true) }
            .onDisappear { PlayerOrientation.setInPlayer(false) }
    }
}

private struct PlayerContent: View {
    @State private var chromeVisible = true
    @State private var settingsVisible = false
    @State private var queueVisible = false
    @State private var roomVisible = false
    @State private var inviteVisible = false
    @State private var skipIndicator: SkipIndicator?
    @State private var dragOffset: CGFloat = 0
    @State private var fillsScreen = false
    @State private var bottomInset: CGFloat = 0
    /// Bumped by every touch on the controls, so they never fade while in use.
    @State private var activity = 0
    @GestureState private var isHeld = false
    @Environment(\.verticalSizeClass) private var verticalSizeClass
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    private struct SkipIndicator: Equatable {
        let isBack: Bool
        let count: Int
    }

    private struct IdleKey: Equatable {
        let canIdle: Bool
        let activity: Int
    }

    /// Idle time before the controls fade.
    private static let chromeIdle = Duration.seconds(4)
    /// How long a press must last to count as holding.
    private static let holdDelay = 0.4
    /// How far down, in points, a drag must go to leave the player.
    private static let dismissDistance: CGFloat = 110

    /// How far the controls stay from each edge of the screen, so those in a corner have even gaps.
    private var margin: CGFloat { theme.gap * 1.5 }

    /// Lying down, a phone has nothing in its corners. Neither has an iPad, except in a window, which has buttons there.
    private var reachesCorners: Bool {
        verticalSizeClass == .compact || (UIDevice.current.userInterfaceIdiom == .pad && fillsScreen)
    }

    private var item: MediaItem? { app.player.current }
    private var state: PlaybackState { app.player.controller.state }
    private var isLive: Bool { item?.playable == .live }
    private var isPlaying: Bool { state.status == .playing }

    private var durationMs: UInt64? {
        app.player.durationMs
    }

    private var isWaiting: Bool {
        if state.status == .loading { return true }
        return state.isBuffering && isPlaying
    }

    private var motion: Animation {
        reduceMotion ? MultiplexMotion.reducedMotionFade() : MultiplexTokens.Motion.lift(for: theme.tier)
    }

    private var panelVisible: Bool { settingsVisible || queueVisible || roomVisible }

    private var failure: Problem? { app.player.failure }

    var body: some View {
        ZStack {
            theme.palette.canvas.color.ignoresSafeArea()
            PlayerSurface(controller: app.player.controller)
                .ignoresSafeArea()
                .accessibilityLabel(item?.title ?? "Video")
            if let text = app.player.activeSubtitleText {
                SubtitleOverlay(text: text, clearance: chromeVisible ? theme.gap * 4 : 0)
            }
            touchLayer
            if chromeVisible { scrims.transition(.opacity) }
            if let skipIndicator { indicator(skipIndicator) }
            if app.player.isHoldingFastForward { speedBadge }
            if let failure {
                PlaybackErrorCard(problem: failure)
            } else if chromeVisible {
                centerControls.transition(.opacity)
            } else if isWaiting {
                ProgressView().controlSize(.large).tint(theme.palette.textPrimary.color)
            }
            VStack(spacing: theme.gap / 2) {
                if chromeVisible { topBar.transition(.opacity) }
                Spacer(minLength: 0)
                prompts
                if chromeVisible { bottomBar.transition(.opacity) }
            }
            .ignoresSafeArea(edges: reachesCorners ? .all : [])
            if roomVisible { roomDrawer }
        }
        .onGeometryChange(for: CGFloat.self) { $0.safeAreaInsets.bottom } action: { bottomInset = $0 }
        .onGeometryChange(for: CGSize.self) {
            let insets = $0.safeAreaInsets
            return CGSize(width: $0.size.width + insets.leading + insets.trailing, height: $0.size.height + insets.top + insets.bottom)
        } action: { fillsScreen = PlayerOrientation.screenSize == $0 }
        .offset(y: dragOffset)
        .background(theme.palette.canvas.color.ignoresSafeArea())
        .environment(\.chromeBackdrop, state.isHDR ? .hdrVideo : .sdrVideo)
        .animation(motion, value: chromeVisible)
        .animation(motion, value: roomVisible)
        .animation(motion, value: skipIndicator)
        .animation(motion, value: app.player.isHoldingFastForward)
        .animation(motion, value: app.player.activeMarker?.id)
        .animation(motion, value: app.player.shouldShowUpNext)
        .persistentSystemOverlays(.hidden)
        .statusBarHidden()
        .sheet(isPresented: $inviteVisible) {
            Group {
                if app.room.isActive {
                    InviteSheet(purpose: .activeRoom) { inviteVisible = false }
                } else if let item {
                    InviteSheet(purpose: .newRoom(item)) { inviteVisible = false }
                }
            }
            .environment(app)
            .environment(\.multiplexTheme, theme)
        }
        .task(id: IdleKey(canIdle: chromeVisible && isPlaying && !panelVisible, activity: activity)) {
            guard chromeVisible, isPlaying, !panelVisible else { return }
            try? await Task.sleep(for: Self.chromeIdle)
            if !Task.isCancelled { chromeVisible = false }
        }
        // A channel left on outlasts the listings it was opened with.
        .task(id: isLive) { if isLive { await app.keepGuideCurrent() } }
        .task(id: skipIndicator) {
            guard skipIndicator != nil else { return }
            try? await Task.sleep(for: .milliseconds(650))
            if !Task.isCancelled { skipIndicator = nil }
        }
        .onChange(of: isHeld) { _, held in
            if held { app.player.beginFastForward() } else { app.player.endFastForward() }
        }
        .onChange(of: app.room.isActive) { _, active in
            if !active { roomVisible = false }
        }
        .accessibilityAction(.escape) { app.minimizePlayer() }
    }

    // MARK: Gestures

    private var touchLayer: some View {
        GeometryReader { proxy in
            Color.clear
                .contentShape(Rectangle())
                .onTapGesture(count: 2) { location in
                    guard skip(back: location.x < proxy.size.width / 2) else { return }
                    skipIndicator = SkipIndicator(isBack: location.x < proxy.size.width / 2, count: (skipIndicator?.count ?? 0) + 1)
                }
                .onTapGesture {
                    if roomVisible { roomVisible = false } else { chromeVisible.toggle() }
                }
                .gesture(swipeDown)
                .simultaneousGesture(hold)
        }
        .ignoresSafeArea()
        .accessibilityElement()
        .accessibilityLabel(chromeVisible ? "Hide controls" : "Show controls")
        .accessibilityAddTraits(.isButton)
        .accessibilityAction { chromeVisible.toggle() }
    }

    private var hold: some Gesture {
        LongPressGesture(minimumDuration: Self.holdDelay)
            .sequenced(before: DragGesture(minimumDistance: 0))
            .updating($isHeld) { value, held, _ in
                if case .second(true, _) = value { held = true }
            }
    }

    private var swipeDown: some Gesture {
        DragGesture(minimumDistance: theme.gap)
            .onChanged { value in
                guard !isHeld, value.translation.height > abs(value.translation.width) else { return }
                dragOffset = value.translation.height
            }
            .onEnded { value in
                if !isHeld, dragOffset > 0,
                   value.translation.height > Self.dismissDistance || value.predictedEndTranslation.height > Self.dismissDistance * 3 {
                    app.minimizePlayer()
                } else {
                    withAnimation(motion) { dragOffset = 0 }
                }
            }
    }

    @discardableResult private func skip(back: Bool) -> Bool {
        guard let target = app.player.skipTarget(back: back) else { return false }
        activity += 1
        app.seek(to: target)
        return true
    }

    // MARK: Over the picture

    private var scrims: some View {
        let canvas = theme.palette.canvas.color
        return VStack(spacing: 0) {
            LinearGradient(colors: [canvas.opacity(0.8), canvas.opacity(0)], startPoint: .top, endPoint: .bottom)
                .frame(maxHeight: .infinity)
            LinearGradient(colors: [canvas.opacity(0), canvas.opacity(0.8)], startPoint: .top, endPoint: .bottom)
                .frame(height: theme.gap * 6)
        }
        .ignoresSafeArea()
        .allowsHitTesting(false)
    }

    private func indicator(_ skip: SkipIndicator) -> some View {
        Label(skip.isBack ? "−10s" : "+10s", systemImage: skip.isBack ? "gobackward.10" : "goforward.10")
            .font(theme.font(.body).weight(.semibold).monospacedDigit())
            .foregroundStyle(theme.palette.textPrimary.color)
            .padding(.horizontal, theme.gap)
            .padding(.vertical, theme.gap / 2)
            .multiplexGlass(in: Capsule())
            .padding(.horizontal, theme.gap * 4)
            .frame(maxWidth: .infinity, alignment: skip.isBack ? .leading : .trailing)
            .allowsHitTesting(false)
            .transition(.opacity)
    }

    private var speedBadge: some View {
        Label("2×", systemImage: "forward.fill")
            .font(theme.font(.caption).weight(.semibold))
            .foregroundStyle(theme.palette.textPrimary.color)
            .padding(.horizontal, theme.gap * 0.8)
            .padding(.vertical, theme.gap * 0.4)
            .multiplexGlass(in: Capsule())
            .frame(maxHeight: .infinity, alignment: .top)
            .padding(.top, theme.gap)
            .allowsHitTesting(false)
            .transition(.opacity)
            .accessibilityLabel("Playing at double speed")
    }

    private var centerControls: some View {
        let side = theme.gap * 3.2, middle = theme.gap * 4.5
        return HStack(spacing: theme.gap * 1.6) {
            skipButton("gobackward.10", size: side, label: "Back 10 seconds", back: true)
            Button {
                activity += 1
                app.togglePlay()
            } label: {
                Group {
                    if isWaiting {
                        ProgressView().controlSize(.large).tint(theme.palette.textPrimary.color)
                    } else {
                        Image(systemName: isPlaying ? "pause.fill" : "play.fill")
                            .font(.system(size: middle * 0.42))
                    }
                }
                .foregroundStyle(theme.palette.textPrimary.color)
                .frame(width: middle, height: middle)
                .multiplexGlass(in: Circle(), interactive: true)
            }
            .multiplexPressStyle()
            .accessibilityLabel(state.isUnderWay ? "Pause" : "Play")
            skipButton("goforward.10", size: side, label: "Forward 10 seconds", back: false)
        }
        .multiplexGlassGroup()
    }

    @ViewBuilder private func skipButton(_ symbol: String, size: CGFloat, label: String, back: Bool) -> some View {
        let button = circleButton(symbol, size: size, label: label) { skip(back: back) }
        if isLive {
            // A paused channel falls behind while nothing else changes.
            LiveClock { _ in
                let goes = app.player.skipTarget(back: back) != nil
                button.disabled(!goes).opacity(goes ? 1 : 0.4)
            }
        } else {
            button
        }
    }

    private func circleButton(_ symbol: String, size: CGFloat, label: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Image(systemName: symbol)
                .font(.system(size: size * 0.4, weight: .semibold))
                .foregroundStyle(theme.palette.textPrimary.color)
                .frame(width: size, height: size)
                .multiplexGlass(in: Circle(), interactive: true)
        }
        .multiplexPressStyle()
        .accessibilityLabel(label)
    }

    // MARK: Bars

    private var topBar: some View {
        HStack(alignment: .top, spacing: theme.gap) {
            titleBlock
            Spacer(minLength: 0)
            topButtons
        }
        .padding(.top, reachesCorners ? margin : theme.gap)
        .padding(.horizontal, margin)
    }

    @ViewBuilder private var titleBlock: some View {
        if isLive {
            LiveClock { now in
                let live = app.liveTitle(at: now)
                VStack(alignment: .leading, spacing: theme.gap / 4) {
                    Text(live.title)
                        .font(theme.font(.title).weight(.bold))
                        .foregroundStyle(theme.palette.textPrimary.color)
                        .lineLimit(titleLines(hasDetail: live.detail != nil))
                        .accessibilityAddTraits(.isHeader)
                    if let detail = live.detail {
                        Text(detail)
                            .font(theme.font(.caption))
                            .foregroundStyle(theme.palette.textPrimary.color.opacity(0.9))
                            .lineLimit(1)
                    }
                }
            }
        } else {
            itemTitle
        }
    }

    /// On a phone held sideways, two large lines would push the ones below behind the buttons in the middle.
    private func titleLines(hasDetail: Bool) -> Int {
        let size = theme.dynamicTypeSize
        return verticalSizeClass == .compact && size.isAccessibilitySize && (hasDetail || size > .accessibility2) ? 1 : 2
    }

    private var itemTitle: some View {
        VStack(alignment: .leading, spacing: theme.gap / 4) {
            Text(item?.detailTitle ?? "")
                .font(theme.font(.title).weight(.bold))
                .foregroundStyle(theme.palette.textPrimary.color)
                .lineLimit(titleLines(hasDetail: item?.detailSubtitle != nil))
                .accessibilityAddTraits(.isHeader)
            if let subtitle = item?.detailSubtitle {
                HStack(spacing: theme.gap / 2) {
                    if let code = item?.episodeCode { BadgeLabel(text: code) }
                    Text(subtitle)
                        .font(theme.font(.caption))
                        .foregroundStyle(theme.palette.textPrimary.color.opacity(0.9))
                        .lineLimit(1)
                }
            }
            HStack(spacing: theme.gap * 0.8) {
                if let year = item?.year { Text(String(year)) }
                if let rating = item?.contentRating { BadgeLabel(text: rating, outlined: true) }
                if let runtime = item?.runtimeLabel { Text(runtime) }
                if let library = libraryTitle { Text(library) }
                if app.room.isActive { roomStatus }
            }
            .font(theme.font(.overline))
            .foregroundStyle(theme.palette.textSecondary.color)
            .lineLimit(1)
        }
    }

    private var libraryTitle: String? {
        guard let item, app.player.hasMatchingPlaybackServer else { return nil }
        return item.librarySectionTitle ?? app.libraryRef(for: item).flatMap { app.section(for: $0)?.title }
    }

    @ViewBuilder private var roomStatus: some View {
        switch app.room.shownSync {
        case .solo:
            EmptyView()
        case .inSync:
            Label(WatchTogetherCopy.inSync, systemImage: "person.2.fill")
                .foregroundStyle(theme.palette.syncActive.color)
        case let .correcting(rate):
            Label(rate >= 1 ? WatchTogetherCopy.catchingUp : WatchTogetherCopy.easingBack, systemImage: "arrow.triangle.2.circlepath")
                .foregroundStyle(theme.palette.warning.color)
        case .reconnecting:
            Label(WatchTogetherCopy.reconnecting, systemImage: "arrow.triangle.2.circlepath")
                .foregroundStyle(theme.palette.warning.color)
        case .disconnected:
            Button { roomVisible = true } label: {
                Label(WatchTogetherCopy.disconnected(reason: nil), systemImage: "wifi.exclamationmark")
                    .foregroundStyle(theme.palette.offline.color)
            }
            .buttonStyle(.plain)
            .accessibilityHint("Opens the room to reconnect or leave")
        }
    }

    private var topButtons: some View {
        HStack(spacing: theme.gap / 2) {
            if AVPictureInPictureController.isPictureInPictureSupported(), state.isPictureInPicturePossible || state.isPictureInPictureActive {
                Button { app.player.controller.togglePictureInPicture() } label: {
                    MultiplexDeckCircleIcon(systemImage: state.isPictureInPictureActive ? "pip.exit" : "pip.enter")
                }
                .accessibilityLabel(state.isPictureInPictureActive ? "Exit Picture in Picture" : "Picture in Picture")
            }
            MultiplexDeckCircleIcon(systemImage: "airplayvideo")
                .accessibilityHidden(true)
                .overlay { AirPlayButton().accessibilityLabel("AirPlay") }
            if app.room.isActive {
                Button { roomVisible.toggle() } label: { MultiplexDeckCircleIcon(systemImage: "person.2.fill") }
                    .accessibilityLabel(WatchTogetherCopy.title)
            } else if app.player.hasMatchingPlaybackServer, item?.playable == .video {
                Button { inviteVisible = true } label: { MultiplexDeckCircleIcon(systemImage: "person.badge.plus") }
                    .accessibilityLabel(WatchTogetherCopy.title)
            }
            if app.player.queue?.upNext.isEmpty == false {
                Button { queueVisible = true } label: { MultiplexDeckCircleIcon(systemImage: "list.bullet") }
                    .accessibilityLabel("Queue")
                    .popover(isPresented: $queueVisible) {
                        ScrollView {
                            QueueList().padding(.vertical, theme.gap * 1.2)
                        }
                        .scrollBounceBehavior(.basedOnSize)
                        .frame(width: theme.posterWidth * 3)
                        .environment(app)
                        .environment(\.multiplexTheme, theme)
                        .presentationCompactAdaptation(.popover)
                    }
            }
            if !isLive {
                Button { settingsVisible = true } label: { MultiplexDeckCircleIcon(systemImage: "gearshape.fill") }
                    .accessibilityLabel("Playback settings")
                    .popover(isPresented: $settingsVisible) {
                        PlayerSettingsMenu()
                            .environment(app)
                            .environment(\.multiplexTheme, theme)
                            .presentationCompactAdaptation(.popover)
                    }
            }
            if !app.room.isActive, failure == nil {
                Button { app.minimizePlayer() } label: { MultiplexDeckCircleIcon(systemImage: "chevron.down") }
                    .accessibilityLabel("Minimize")
            }
            Button { app.closePlayer() } label: { MultiplexDeckCircleIcon(systemImage: "xmark") }
                .accessibilityLabel("Close")
        }
        .multiplexPressStyle()
        .multiplexGlassGroup()
    }

    @ViewBuilder private var prompts: some View {
        VStack(alignment: .trailing, spacing: theme.gap / 2) {
            if app.player.shouldShowUpNext, let next = app.player.upNextItem {
                UpNextCard(
                    episode: next,
                    countdownSeconds: app.player.upNextCountdownSeconds,
                    onPlay: { app.player.playUpNext() },
                    onDismiss: { app.player.dismissUpNext() }
                )
                .transition(.move(edge: .trailing).combined(with: .opacity))
            } else if let marker = app.player.activeMarker {
                SkipMarkerPill(marker: marker) { app.skipActiveMarker() }
                    .transition(.move(edge: .bottom).combined(with: .opacity))
            }
        }
        .frame(maxWidth: .infinity, alignment: .trailing)
        .padding(.bottom, chromeVisible ? 0 : margin)
        .padding(.horizontal, margin)
    }

    private var bottomBar: some View {
        Group {
            if isLive {
                LiveClock { now in LiveProgressBar(progress: app.liveProgress(at: now)) }
            } else {
                Scrubber(positionMs: state.positionMs, durationMs: durationMs ?? 0) { position in
                    activity += 1
                    app.seek(to: position)
                } onDrag: {
                    activity += 1
                }
            }
        }
        .padding(.horizontal, margin)
        .padding(.bottom, theme.gap / 2 + (reachesCorners ? bottomInset : 0))
    }

    private var roomDrawer: some View {
        RoomPanel(onInvite: { inviteVisible = true })
            .frame(maxWidth: theme.posterWidth * 2.4)
            .padding(.vertical, theme.gap)
            .padding(.horizontal, verticalSizeClass == .compact ? 0 : theme.edgeInset)
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .trailing)
            .transition(.move(edge: .trailing).combined(with: .opacity))
    }
}

/// Elapsed time, the bar, total time. Dragging anywhere along the bar previews the position and
/// seeks on release.
private struct Scrubber: View {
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

/// Quality, speed, audio and subtitles, each showing its current value, and the Auto Play switch.
private struct PlayerSettingsMenu: View {
    @State private var pane = Pane.root
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    private enum Pane: String {
        case root
        case quality = "Quality"
        case speed = "Playback Speed"
        case audio = "Audio Stream"
        case subtitles = "Subtitles"
    }

    private struct Track: Identifiable {
        let id: String
        let title: String
        let detail: String?
        let isSelected: Bool
        let select: () -> Void
    }

    var body: some View {
        @Bindable var player = app.player
        ScrollView {
            VStack(alignment: .leading, spacing: 0) {
                switch pane {
                case .root:
                    root
                    Divider().padding(.vertical, theme.gap / 4)
                    Toggle("Auto Play", isOn: $player.autoPlaysNextEpisode)
                        .font(theme.font(.overline))
                        .tint(theme.palette.syncActive.color)
                        .padding(.horizontal, theme.gap / 2)
                        .frame(minHeight: 44)
                case .quality:
                    back
                    ForEach(PlaybackQuality.allCases) { quality in
                        option(quality.label, isSelected: quality == player.quality) { player.setQuality(quality) }
                    }
                case .speed:
                    back
                    ForEach(PlayerModel.availableSpeeds, id: \.self) { speed in
                        option(Self.label(speed: speed), isSelected: speed == player.playbackSpeed) { player.setPlaybackSpeed(speed) }
                    }
                case .audio:
                    back
                    tracks(audio)
                case .subtitles:
                    back
                    tracks(subtitles)
                }
            }
            .padding(theme.gap / 2)
        }
        .scrollBounceBehavior(.basedOnSize)
        .frame(width: theme.gap * 18)
        .frame(maxHeight: theme.gap * 17)
        .foregroundStyle(theme.palette.textPrimary.color)
    }

    @ViewBuilder private var root: some View {
        let player = app.player
        if player.hasMatchingPlaybackServer {
            link(.quality, value: player.quality.label)
        }
        // A local speed would pull this viewer out of a room's sync.
        if !app.room.isActive {
            link(.speed, value: Self.label(speed: player.playbackSpeed))
        }
        link(.audio, value: audio.first(where: \.isSelected)?.title ?? "Default", isEnabled: audio.count > 1)
        link(.subtitles, value: subtitles.first(where: \.isSelected)?.title ?? "None", isEnabled: subtitles.count > 1)
    }

    private func link(_ target: Pane, value: String, isEnabled: Bool = true) -> some View {
        Button { pane = target } label: {
            HStack(spacing: theme.gap / 2) {
                Text(target.rawValue)
                Spacer(minLength: theme.gap / 2)
                Text(value)
                    .font(theme.fineFont)
                    .foregroundStyle(theme.palette.textSecondary.color)
                if isEnabled {
                    Image(systemName: "chevron.right")
                        .font(theme.fineFont)
                        .foregroundStyle(theme.palette.textSecondary.color)
                }
            }
            .lineLimit(1)
            .modifier(MenuRow())
        }
        .buttonStyle(.plain)
        .disabled(!isEnabled)
        .accessibilityValue(value)
    }

    private var back: some View {
        VStack(spacing: 0) {
            Button { pane = .root } label: {
                HStack(spacing: theme.gap / 2) {
                    Image(systemName: "chevron.left").foregroundStyle(theme.palette.textSecondary.color)
                    Text(pane.rawValue).fontWeight(.medium)
                    Spacer(minLength: 0)
                }
                .modifier(MenuRow())
            }
            .buttonStyle(.plain)
            .accessibilityHint("Back to playback settings")
            Divider().padding(.vertical, theme.gap / 4)
        }
    }

    private func tracks(_ tracks: [Track]) -> some View {
        ForEach(tracks) { option($0.title, detail: $0.detail, isSelected: $0.isSelected, select: $0.select) }
    }

    private func option(_ title: String, detail: String? = nil, isSelected: Bool, select: @escaping () -> Void) -> some View {
        Button {
            select()
            pane = .root
        } label: {
            HStack(spacing: theme.gap / 2) {
                Image(systemName: "checkmark").opacity(isSelected ? 1 : 0)
                VStack(alignment: .leading, spacing: 0) {
                    Text(title)
                    if let detail {
                        Text(detail)
                            .font(theme.fineFont)
                            .foregroundStyle(theme.palette.textSecondary.color)
                    }
                }
                Spacer(minLength: 0)
            }
            .modifier(MenuRow())
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(isSelected ? .isSelected : [])
    }

    /// Plex's own streams when the item is playing from its server, the file's otherwise.
    private var audio: [Track] {
        let player = app.player
        let streams = player.current?.audioStreams ?? []
        guard player.hasMatchingPlaybackServer, !streams.isEmpty else {
            return player.controller.state.audioTracks.map { track in
                Track(id: track.id, title: track.displayName, detail: nil, isSelected: track.isSelected) { player.selectAVAudioTrack(id: track.id) }
            }
        }
        let rows = MediaStream.trackPresentations(for: streams)
        return streams.map { stream in
            Track(
                id: String(stream.id), title: rows[stream.id]?.title ?? stream.label, detail: rows[stream.id]?.detail,
                isSelected: player.selectedPlexAudioID == stream.id
            ) { player.selectPlexAudioStream(stream.id) }
        }
    }

    /// `None` first, then every subtitle track.
    private var subtitles: [Track] {
        let player = app.player
        let streams = player.current?.subtitleStreams ?? []
        guard player.hasMatchingPlaybackServer, !streams.isEmpty else {
            let tracks = player.controller.state.subtitleTracks
            let off = Track(id: "none", title: "None", detail: nil, isSelected: !tracks.contains(where: \.isSelected)) { player.selectAVSubtitleTrack(id: nil) }
            return [off] + tracks.map { track in
                Track(id: track.id, title: track.displayName, detail: nil, isSelected: track.isSelected) { player.selectAVSubtitleTrack(id: track.id) }
            }
        }
        let rows = MediaStream.trackPresentations(for: streams)
        let off = Track(id: "none", title: "None", detail: nil, isSelected: player.selectedPlexSubtitleID == nil) { player.selectPlexSubtitleStream(nil) }
        return [off] + streams.map { stream in
            Track(
                id: String(stream.id), title: rows[stream.id]?.title ?? stream.label, detail: rows[stream.id]?.detail,
                isSelected: player.selectedPlexSubtitleID == stream.id
            ) { player.selectPlexSubtitleStream(stream.id) }
        }
    }

    private static func label(speed: Double) -> String {
        if speed == 1 { return "Normal" }
        return speed.rounded() == speed ? "\(Int(speed))×" : "\(speed)×"
    }
}

private struct MenuRow: ViewModifier {
    @Environment(\.multiplexTheme) private var theme

    func body(content: Content) -> some View {
        content
            .font(theme.font(.overline))
            .padding(.horizontal, theme.gap / 2)
            .frame(maxWidth: .infinity, minHeight: 40, alignment: .leading)
            .contentShape(Rectangle())
    }
}
#endif
