#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import MultiplexMedia
import SwiftUI

/// Full-screen video with Multiplex transport and, in a room, the Watch Together drawer.
/// Chrome hides on idle and never puts Liquid Glass over HDR frames.
public struct PlayerScreen: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @State private var chromeVisible = true
    @State private var roomVisible = false

    /// Idle time before playback chrome hides. Behavioural, not a motion token.
    static let chromeIdle = Duration.seconds(4)

    public init() {}

    public var body: some View {
        let controller = app.player.controller
        let state = controller.state
        ZStack(alignment: .bottom) {
            Color.black.ignoresSafeArea()
            PlayerSurface(controller: controller)
                .ignoresSafeArea()
                .accessibilityLabel(app.player.current?.title ?? "Video")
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
        .overlay(alignment: .trailing) {
            if roomVisible {
                RoomPanel()
                    .frame(maxWidth: theme.vh(100) * CGFloat(MultiplexTokens.Primitive.heroBackdrop.ratio) * CGFloat(MultiplexTokens.Primitive.chatDrawerWidthPct / 100))
                    .multiplexGlass(in: RoundedRectangle(cornerRadius: theme.sheetRadius))
                    .padding(theme.edgeInset)
                    .transition(.move(edge: .trailing))
            }
        }
        .environment(\.chromeBackdrop, state.isHDR ? .hdrVideo : .sdrVideo)
        .animation(MultiplexTokens.Motion.lift(for: theme.tier), value: chromeVisible)
        .animation(MultiplexTokens.Motion.lift(for: theme.tier), value: roomVisible)
        .task(id: chromeVisible) {
            // Chrome fades after a few seconds of playback; any interaction brings it back.
            guard chromeVisible, state.status == .playing else { return }
            try? await Task.sleep(for: Self.chromeIdle)
            if !Task.isCancelled { chromeVisible = false }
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
        }
    }
}
#endif
