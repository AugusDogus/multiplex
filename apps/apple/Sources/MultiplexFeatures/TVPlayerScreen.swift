#if os(tvOS)
import Foundation
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import MultiplexMedia
import SwiftUI

/// Apple TV's full-screen video with Multiplex transport, quality & track & speed pickers,
/// sidecar WebVTT/SRT subtitle overlay, Skip Intro/Credits pill, Up Next countdown card, and
/// Watch Together room drawer. Chrome hides on idle and never puts Liquid Glass over HDR frames.
public struct PlayerScreen: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @State private var chromeVisible = true
    @State private var roomDrawer = RoomDrawer.hidden
    @State private var roomInviteVisible = false
    @State private var tracksVisible = false
    @State private var startRoomVisible = false

    /// The room panel over the video. The lobby opens by itself while the room waits to start
    /// and closes once playback begins; a panel the viewer opened stays until they close it.
    private enum RoomDrawer {
        case hidden
        case lobby
        case opened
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
                        SubtitleOverlay(text: subtitleText, clearance: chromeVisible
                            ? theme.vh(MultiplexTokens.Primitive.transportBarHeightVh) + theme.edgeInset * 2
                            : 0)
                    }
                }

            if case let .failed(message) = state.status {
                PlaybackErrorCard(message: PlexError.sanitizeUserMessage(message))
            } else if let err = app.player.error {
                PlaybackErrorCard(message: err.userFacingMessage)
            }

            VStack(spacing: 0) {
                if chromeVisible {
                    topChromeOverlay(state: state, controller: controller)
                        .transition(.move(edge: .top).combined(with: .opacity))
                }

                Spacer(minLength: 0)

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
            if roomDrawer != .hidden {
                roomPanel
                    .frame(maxWidth: CGFloat(theme.capabilities.posterWidth) * 1.8)
                    .padding(theme.edgeInset)
                    .focusSection()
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
        .animation(reduceMotion ? MultiplexMotion.reducedMotionFade() : MultiplexTokens.Motion.lift(for: theme.tier), value: app.player.activeMarker?.id)
        .animation(reduceMotion ? MultiplexMotion.reducedMotionFade() : MultiplexTokens.Motion.lift(for: theme.tier), value: app.player.shouldShowUpNext)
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
    }

    /// True while the open room panel offers Start, which then outranks the deck's Play.
    private var lobbyShowsStart: Bool {
        guard roomDrawer != .hidden, case .host = app.roomStartControl else { return false }
        return true
    }

    private var roomPanel: some View {
        RoomPanel(onInvite: { roomInviteVisible = true })
    }

    private func topChromeOverlay(state: PlaybackState, controller: PlaybackController) -> some View {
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
                Spacer(minLength: 0)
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
            .multiplexGlassGroup()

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

private struct TrackPickerSheet: View {
    let dismiss: () -> Void
    @Environment(AppModel.self) private var app

    var body: some View {
        @Bindable var player = app.player
        let state = app.player.controller.state
        let plexAudio = app.player.current?.audioStreams ?? []
        let plexSubtitles = app.player.current?.subtitleStreams ?? []
        let audioRows = MediaStream.trackPresentations(for: plexAudio)
        let subtitleRows = MediaStream.trackPresentations(for: plexSubtitles)
        let usesPlexStreams = app.player.hasMatchingPlaybackServer && (!plexAudio.isEmpty || !plexSubtitles.isEmpty)
        let isLive = app.player.current?.playable == .live

        NavigationStack {
            List {
                if !isLive {
                    Section {
                        Toggle("Auto Play", isOn: $player.autoPlaysNextEpisode)
                    }
                }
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
        }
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
#endif
