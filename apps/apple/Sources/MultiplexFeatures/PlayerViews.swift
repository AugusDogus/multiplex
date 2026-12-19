#if os(iOS) || os(tvOS)
import Foundation
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import MultiplexMedia
import SwiftUI

/// Full-screen video with Multiplex transport, track & speed pickers, Skip Intro/Credits pill,
/// Up Next card, and Watch Together room drawer. Chrome hides on idle and never puts Liquid Glass
/// over HDR frames.
public struct PlayerScreen: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @State private var chromeVisible = true
    @State private var roomVisible = false
    @State private var tracksVisible = false

    /// Idle time before playback chrome hides. Behavioural, not a motion token.
    static let chromeIdle = Duration.seconds(4)

    public init() {}

    public var body: some View {
        let controller = app.player.controller
        let state = controller.state
        let isLive = state.durationMs == nil && app.player.current?.playable == .live
        ZStack(alignment: .bottom) {
            theme.palette.canvas.color.ignoresSafeArea()
            PlayerSurface(controller: controller)
                .ignoresSafeArea()
                .accessibilityLabel(app.player.current?.title ?? "Video")

            VStack(alignment: .trailing, spacing: theme.gap / 2) {
                if app.player.shouldShowUpNext, let next = app.player.upNextEpisode {
                    UpNextCard(
                        episode: next,
                        onPlay: { app.player.playUpNext() },
                        onDismiss: { app.player.upNextDismissed = true }
                    )
                    .padding(.horizontal, theme.edgeInset)
                    .transition(.move(edge: .trailing).combined(with: .opacity))
                }

                if let marker = app.player.activeMarker {
                    SkipMarkerPill(marker: marker) {
                        app.player.skipActiveMarker()
                    }
                    .padding(.horizontal, theme.edgeInset)
                    .padding(.bottom, chromeVisible ? 0 : theme.edgeInset)
                    .transition(.move(edge: .bottom).combined(with: .opacity))
                }

                if chromeVisible {
                    MultiplexTransport(
                        title: app.player.current?.title ?? "",
                        positionMs: state.positionMs,
                        durationMs: state.durationMs,
                        isPlaying: state.status == .playing,
                        sync: app.room.isActive ? app.room.sync : .solo,
                        onTogglePlay: { app.togglePlay() },
                        onSeek: { app.seek(to: $0) }
                    ) {
                        if !app.room.isActive && !isLive {
                            speedControl
                        }
                        if hasSelectableTracks {
                            Button("Audio & Subtitles", systemImage: "captions.bubble") {
                                tracksVisible = true
                            }
                            .labelStyle(.iconOnly)
                        }
                        #if os(iOS)
                        AirPlayButton()
                            .frame(width: theme.size(.title), height: theme.size(.title))
                        #endif
                        Button("Watch Together", systemImage: "person.2.fill") { roomVisible.toggle() }
                            .labelStyle(.iconOnly)
                        Button("Close", systemImage: "xmark") { app.player.stop() }
                            .labelStyle(.iconOnly)
                    }
                    .transition(.move(edge: .bottom).combined(with: .opacity))
                }
            }
        }
        .overlay(alignment: .trailing) {
            if roomVisible {
                RoomPanel()
                    .frame(maxWidth: theme.vh(100) * CGFloat(MultiplexTokens.Primitive.heroBackdrop.ratio) * CGFloat(MultiplexTokens.Primitive.chatDrawerWidthPct / 100))
                    .multiplexGlass(in: RoundedRectangle(cornerRadius: theme.sheetRadius))
                    .padding(theme.edgeInset)
                    .transition(.move(edge: .trailing))
            }
        }
        .multiplexSheet(isPresented: $tracksVisible) {
            TrackPickerSheet(dismiss: { tracksVisible = false })
                .environment(app)
        }
        .environment(\.chromeBackdrop, state.isHDR ? .hdrVideo : .sdrVideo)
        .animation(MultiplexTokens.Motion.lift(for: theme.tier), value: chromeVisible)
        .animation(MultiplexTokens.Motion.lift(for: theme.tier), value: roomVisible)
        .animation(MultiplexTokens.Motion.lift(for: theme.tier), value: app.player.activeMarker?.id)
        .animation(MultiplexTokens.Motion.lift(for: theme.tier), value: app.player.shouldShowUpNext)
        .task(id: chromeVisible) {
            // Chrome fades after a few seconds of playback; any interaction brings it back.
            guard chromeVisible, state.status == .playing else { return }
            try? await Task.sleep(for: Self.chromeIdle)
            if !Task.isCancelled && !tracksVisible && !roomVisible { chromeVisible = false }
        }
        #if os(iOS)
        .onTapGesture { chromeVisible.toggle() }
        .persistentSystemOverlays(.hidden)
        .statusBarHidden(!chromeVisible)
        #else
        .onPlayPauseCommand { app.togglePlay() }
        .onExitCommand { if chromeVisible { app.player.stop() } else { chromeVisible = true } }
        .onMoveCommand { _ in chromeVisible = true }
        #endif
    }

    private var hasSelectableTracks: Bool {
        let state = app.player.controller.state
        if !state.audioTracks.isEmpty || !state.subtitleTracks.isEmpty { return true }
        guard let item = app.player.current else { return false }
        return !item.audioStreams.isEmpty || !item.subtitleStreams.isEmpty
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
            Text(Self.speedLabel(app.player.playbackSpeed))
                .font(theme.font(.caption).monospacedDigit())
        }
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
                .font(theme.font(.caption))
                .foregroundStyle(theme.palette.textPrimary.color)
                .padding(.horizontal, theme.gap)
                .padding(.vertical, theme.gap / 2)
                .multiplexGlass(in: Capsule(), interactive: true)
        }
        .buttonStyle(.plain)
    }
}

private struct UpNextCard: View {
    let episode: MediaItem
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
                Text("Up Next")
                    .font(theme.font(.overline))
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
                        .multiplexGlassButton()
                }
                .font(theme.font(.caption))
            }
        }
        .padding(theme.gap / 2)
        .multiplexGlass(in: RoundedRectangle(cornerRadius: theme.sheetRadius), interactive: true)
        .frame(maxWidth: theme.posterWidth * 3)
    }

    private var episodeTitle: String {
        if let season = episode.parentIndex, let number = episode.index {
            return "S\(season) · E\(number) \(episode.title)"
        }
        return episode.title
    }
}

private struct TrackPickerSheet: View {
    let dismiss: () -> Void
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        let state = app.player.controller.state
        let plexAudio = app.player.current?.audioStreams ?? []
        let plexSubtitles = app.player.current?.subtitleStreams ?? []
        let usesAVAudio = !state.audioTracks.isEmpty
        let usesAVSubtitles = !state.subtitleTracks.isEmpty

        NavigationStack {
            List {
                if usesAVAudio || !plexAudio.isEmpty {
                    Section("Audio") {
                        if usesAVAudio {
                            ForEach(state.audioTracks) { track in
                                trackRow(title: track.displayName, selected: track.isSelected) {
                                    app.player.selectAVAudioTrack(id: track.id)
                                }
                            }
                        } else {
                            ForEach(plexAudio) { stream in
                                trackRow(
                                    title: stream.label,
                                    selected: app.player.selectedPlexAudioID == stream.id
                                ) {
                                    app.player.selectPlexAudioStream(stream.id)
                                    dismiss()
                                }
                            }
                        }
                    }
                }

                if usesAVSubtitles || !plexSubtitles.isEmpty {
                    Section("Subtitles") {
                        if usesAVSubtitles {
                            let noneSelected = !state.subtitleTracks.contains(where: \.isSelected)
                            trackRow(title: "Off", selected: noneSelected) {
                                app.player.selectAVSubtitleTrack(id: nil)
                            }
                            ForEach(state.subtitleTracks) { track in
                                trackRow(title: track.displayName, selected: track.isSelected) {
                                    app.player.selectAVSubtitleTrack(id: track.id)
                                }
                            }
                        } else {
                            trackRow(title: "Off", selected: app.player.selectedPlexSubtitleID == nil) {
                                app.player.selectPlexSubtitleStream(nil)
                                dismiss()
                            }
                            ForEach(plexSubtitles) { stream in
                                trackRow(
                                    title: stream.label,
                                    selected: app.player.selectedPlexSubtitleID == stream.id
                                ) {
                                    app.player.selectPlexSubtitleStream(stream.id)
                                    dismiss()
                                }
                            }
                        }
                    }
                }
            }
            .navigationTitle("Audio & Subtitles")
            .toolbar {
                ToolbarItem(placement: .confirmationAction) {
                    Button("Done", action: dismiss)
                }
            }
        }
    }

    private func trackRow(title: String, selected: Bool, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            HStack {
                Text(title)
                    .font(theme.font(.body))
                    .foregroundStyle(theme.palette.textPrimary.color)
                Spacer()
                if selected {
                    Image(systemName: "checkmark")
                        .foregroundStyle(theme.palette.accent.color)
                }
            }
        }
    }
}

/// Seats, chat and reactions for the active room.
public struct RoomPanel: View {
    @Environment(AppModel.self) private var app

    public init() {}

    public var body: some View {
        MultiplexRoom(
            seats: app.room.seats,
            messages: app.room.messages,
            bursts: app.room.bursts,
            canChat: app.room.isActive,
            onSend: { app.room.sendChat($0) },
            onReact: { app.room.react($0) }
        )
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
                Button("Next", systemImage: "forward.fill") { app.player.next() }
                Button("Repeat", systemImage: repeatSymbol) { app.player.cycleRepeat() }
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

/// Rooms on this account, plus the active room.
public struct WatchTogetherView: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    public init() {}

    public var body: some View {
        NavigationStack {
            Group {
                if let room = app.room.room {
                    VStack(alignment: .leading, spacing: theme.gap) {
                        HStack {
                            Text(room.title).font(theme.font(.title))
                            Spacer()
                            Button("Ready") { app.room.setReady(true) }
                            Button("Leave", role: .destructive) { app.room.leave() }
                        }
                        .multiplexGlassButton()
                        RoomPanel()
                    }
                    .padding(theme.edgeInset)
                } else if app.room.rooms.isEmpty {
                    Text("No Watch Together rooms yet. Start one from any movie or episode with Watch Together.")
                        .font(theme.font(.body))
                        .foregroundStyle(theme.palette.textSecondary.color)
                        .padding(theme.edgeInset)
                } else {
                    List(app.room.rooms) { room in
                        Button {
                            Task { await app.room.join(room.id) }
                        } label: {
                            VStack(alignment: .leading) {
                                Text(room.title).font(theme.font(.body))
                                Text(room.users.map(\.title).joined(separator: ", "))
                                    .font(theme.font(.caption))
                                    .foregroundStyle(theme.palette.textSecondary.color)
                            }
                        }
                        .disabled(app.room.isConnecting)
                    }
                }
            }
            .navigationTitle("Watch Together")
            .task { await app.room.refreshRooms() }
            .refreshable { await app.room.refreshRooms() }
            #if os(iOS)
            .toolbar {
                ToolbarItem(placement: .topBarLeading) {
                    MultiplexLogo(size: theme.size(.title))
                        .foregroundStyle(theme.palette.textPrimary.color)
                }
                ToolbarItem(placement: .topBarTrailing) {
                    ServerSwitcherMenu()
                }
            }
            #endif
        }
    }
}
#endif
