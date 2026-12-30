#if os(iOS) || os(tvOS)
import Foundation
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Sidecar subtitles inside the video picture's own bounds, lifted clear of the player's controls.
struct SubtitleOverlay: View {
    let text: String
    /// Height at the foot of the screen the controls take.
    let clearance: CGFloat
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        GeometryReader { proxy in
            let container = proxy.size
            let aspect = aspectRatio
            let fitted: CGSize = aspect > container.width / max(1, container.height)
                ? CGSize(width: container.width, height: container.width / aspect)
                : CGSize(width: container.height * aspect, height: container.height)
            let letterbox = max(0, (container.height - fitted.height) / 2)
            let highest = max(theme.gap / 2, fitted.height * 0.35)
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
                .padding(.bottom, min(highest, max(theme.gap / 2, clearance - letterbox)))
                .frame(width: fitted.width, height: fitted.height, alignment: .bottom)
                .position(x: container.width / 2, y: container.height / 2)
        }
        .ignoresSafeArea()
        .allowsHitTesting(false)
    }

    private var aspectRatio: CGFloat {
        if let ratio = app.player.controller.state.videoAspectRatio, ratio > 0 { return CGFloat(ratio) }
        if let media = app.player.current?.firstPart?.media, let width = media.width, let height = media.height, width > 0, height > 0 {
            return CGFloat(width) / CGFloat(height)
        }
        return CGFloat(MultiplexTokens.Primitive.heroBackdrop.ratio)
    }
}

/// Playback stopped on a problem: try again, take a lower quality, or close.
struct PlaybackErrorCard: View {
    let problem: Problem
    @State private var showsDetails = false
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        VStack(spacing: theme.gap) {
            if app.player.isWaitingForServer {
                ProgressView().controlSize(.large).accessibilityHidden(true)
            } else {
                Image(systemName: "exclamationmark.triangle.fill")
                    .font(theme.font(.display))
                    .foregroundStyle(theme.palette.warning.color)
            }
            Text([problem.message, resumption].compactMap(\.self).joined(separator: " "))
                .font(theme.font(.body))
                .foregroundStyle(theme.palette.textPrimary.color)
                .multilineTextAlignment(.center)
            ViewThatFits(in: .horizontal) {
                HStack(spacing: theme.gap / 2) {
                    recovery
                    leaving
                }
                VStack(spacing: theme.gap / 2) {
                    HStack(spacing: theme.gap / 2) { recovery }
                    HStack(spacing: theme.gap / 2) { leaving }
                }
                VStack(spacing: theme.gap / 2) {
                    recovery
                    leaving
                }
            }
            .lineLimit(1)
            // A row can give a label a fraction of a point too little, which would cut it off.
            .minimumScaleFactor(0.9)
            if showsDetails, let details = problem.details { DetailsText(details) }
        }
        .padding(theme.edgeInset)
        .multiplexGlass(in: RoundedRectangle(cornerRadius: theme.sheetRadius))
        .padding(theme.edgeInset)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
    }

    /// Where the video goes on once it is opened again.
    private var resumption: String? {
        // It says so already.
        if app.player.isWaitingForServer { return nil }
        if app.room.isActive, app.room.link == .connected { return "Trying again goes on from where the room is." }
        guard app.player.current?.playable != .live, app.player.controller.state.positionMs > 0 else { return nil }
        return "Your place is kept."
    }

    @ViewBuilder private var recovery: some View {
        Button(ReachCopy.tryAgain, systemImage: "arrow.clockwise") { app.player.retryCurrent() }
            .multiplexButton(prominent: true)
        if !app.player.isWaitingForServer, app.player.hasMatchingPlaybackServer, app.player.current?.playable != .live, let lower = app.player.quality.lower {
            Button("Lower Quality", systemImage: "slider.horizontal.3") { app.player.setQuality(lower) }
                .multiplexButton()
        }
    }

    @ViewBuilder private var leaving: some View {
        if problem.details != nil { DetailsButton(isOpen: $showsDetails).multiplexButton() }
        Button("Close", role: .cancel) { app.closePlayer() }
            .multiplexButton()
    }
}

/// Skip Intro or Skip Credits, while one is playing.
struct SkipMarkerPill: View {
    let marker: MediaMarker
    let action: () -> Void
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        #if os(tvOS)
        Button(marker.kind == .credits ? "Skip Credits" : "Skip Intro", systemImage: "forward.end.fill", action: action)
            .font(theme.font(.caption).weight(.semibold))
            .multiplexGlassButton()
        #else
        Button(action: action) {
            Label(marker.kind == .credits ? "Skip Credits" : "Skip Intro", systemImage: "forward.end.fill")
                .font(theme.font(.caption).weight(.semibold))
                .foregroundStyle(theme.palette.textPrimary.color)
                .padding(.horizontal, theme.gap)
                .padding(.vertical, theme.gap / 2)
                .multiplexGlass(in: Capsule(), interactive: true)
        }
        .multiplexPressStyle()
        #endif
    }
}

/// A spinner in the color of the label around it. A system one is white, as the focused button on Apple TV is.
struct ButtonSpinner: View {
    var body: some View {
        Image(systemName: "progress.indicator")
            .symbolEffect(.variableColor.iterative, options: .repeating)
            .accessibilityHidden(true)
    }
}

/// The next episode, with a countdown when it starts by itself.
struct UpNextCard: View {
    let episode: MediaItem
    let countdownSeconds: Int?
    /// It is on its way, which can take a moment in a room.
    var isOpening = false
    let onPlay: () -> Void
    let onDismiss: () -> Void
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale

    var body: some View {
        let aspect = MultiplexTokens.Primitive.tileStill
        let thumbWidth = theme.posterWidth * 0.9
        HStack(spacing: theme.gap / 2) {
            Picture(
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
                    // Stays a button while it opens, so that focus does not leave the card.
                    Button { if !isOpening { onPlay() } } label: {
                        Label {
                            Text("Play Now")
                        } icon: {
                            if isOpening { ButtonSpinner() } else { Image(systemName: "play.fill") }
                        }
                    }
                    .multiplexButton(prominent: true)
                    .accessibilityLabel(isOpening ? "Opening the next episode" : "Play Now")
                    if !isOpening {
                        Button("Dismiss", systemImage: "xmark", action: onDismiss)
                            .labelStyle(.iconOnly)
                            .multiplexButton(shape: .circle)
                    }
                }
                .font(theme.font(.caption))
            }
        }
        .padding(theme.gap / 2)
        .multiplexGlass(in: RoundedRectangle(cornerRadius: theme.sheetRadius), interactive: true)
        .frame(maxWidth: theme.posterWidth * 3, alignment: .trailing)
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

/// Active Watch Together room: SyncPlay status, roster with automatic buffer readiness, Start,
/// Plex friend invites, reconnect after a drop, and leave. The view around it presents the friend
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
                sync: app.room.shownSync,
                seats: app.roomSeats,
                notice: app.room.inviteConfirmation,
                isActive: app.room.isActive,
                onStart: app.startRoom,
                onInvite: app.room.isHost ? onInvite : nil,
                onReconnect: { Task { await app.room.reconnect() } },
                onLeave: { app.leaveRoom() }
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
            .multiplexRoomPanel()
        }
    }
}

extension AppModel {
    /// Seconds until the next episode starts by itself. None while it opens, or when that failed.
    var upNextCountdown: Int? { room.goingOn == .staying ? player.upNextCountdownSeconds : nil }

    /// What the lobby says once the others have gone on to the next episode.
    var goneOnHint: String? {
        room.goingOn.next.map { WatchTogetherCopy.goneOn(to: $0, someoneStayed: room.roster.count > 1) }
    }

    /// Follow, in the lobby that the others have left.
    func followRoom() {
        if let next = room.goingOn.next { room.goOn(to: next, why: .asked) }
    }

    /// Everyone invited to the room, and anyone else who is in it.
    var roomParticipants: [LobbyParticipant] {
        guard let joined = room.room, let user = session?.user else { return [] }
        return LobbyRoster.participants(room: joined, seats: room.roster, isPlaying: room.isRoomPlaying, localUser: user, friends: friends)
    }

    /// Who is in the room now, each person once however many devices they are here with.
    var roomSeats: [MultiplexRoom.Seat] {
        roomParticipants.filter { $0.status != .invited }.map { .init(id: $0.id, name: $0.name, isReady: $0.isReady, isHost: $0.isHost, photo: profilePhoto($0.thumb)) }
    }

    /// Start, for anyone, while the room is paused.
    var startRoom: (() -> Void)? {
        guard room.canStart, !room.isRoomPlaying, player.controller.state.status != .playing else { return nil }
        return { self.room.startForEveryone() }
    }
}

extension PlayQueue.Repeat {
    /// What the Repeat button says it does right now.
    var label: String {
        switch self {
        case .off: "Off"
        case .one: "This song"
        case .all: "Everything"
        }
    }
}

extension MediaItem {
    /// The line under a title in the mini player and the queue: artist, show and episode, or year.
    var queueLine: String? {
        switch type {
        case "episode": [grandparentTitle, episodeCode].compactMap(\.self).joined(separator: " · ")
        case "movie": year.map(String.init)
        default: grandparentTitle ?? parentTitle
        }
    }
}

/// Compact now-playing bar. Music has next and repeat, and opens its player; a video left running
/// has close, and opens the player again.
public struct MiniPlayer: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale
    /// Opens the song in large on Apple TV; the other apps have a sheet for it.
    private let onOpenMusic: () -> Void

    public init(onOpenMusic: @escaping () -> Void = {}) { self.onOpenMusic = onOpenMusic }

    public var body: some View {
        if let item = app.player.current {
            let state = app.player.controller.state
            let isMusic = item.playable == .audio
            HStack(spacing: theme.gap * 0.6) {
                #if os(iOS)
                Button {
                    if isMusic { app.router.sheet = .queue } else { app.player.isFullScreen = true }
                } label: {
                    playing(item).contentShape(Rectangle())
                }
                .multiplexPressStyle()
                .accessibilityHint("Opens the player")
                #else
                Button(action: onOpenMusic) { playing(item).contentShape(Rectangle()) }
                    .multiplexPressStyle()
                    .accessibilityHint("Opens the player")
                #endif
                control(state.isUnderWay ? "Pause" : "Play", state.isUnderWay ? "pause.fill" : "play.fill") { app.togglePlay() }
                if isMusic {
                    control("Next", "forward.fill") { app.player.next() }
                    control("Repeat", repeatSymbol, isOn: repeats) { app.player.cycleRepeat() }
                        .accessibilityValue(app.player.queue?.repeatMode.label ?? "Off")
                } else {
                    control("Close", "xmark") { app.closePlayer() }
                }
            }
            .padding(.horizontal, theme.gap)
            .frame(minHeight: height)
            .task(id: state.positionMs / 1000) { if isMusic { app.player.publishNowPlaying() } }
        }
    }

    private var height: CGFloat { theme.vh(MultiplexTokens.Primitive.miniPlayerHeightVh) * Self.heightShare }

    private func playing(_ item: MediaItem) -> some View {
        let art = height - theme.gap * 0.8
        let aspect = item.playable == .audio ? MultiplexTokens.Primitive.miniPlayerArtwork : MultiplexTokens.Primitive.tileStill
        let path = item.playable == .audio ? item.thumb : ItemTile.artworkPath(for: item, shape: .still)
        let width = art * CGFloat(aspect.ratio)
        return HStack(spacing: theme.gap * 0.6) {
            // The title needs the room when its text is large.
            if !theme.dynamicTypeSize.isAccessibilitySize {
                Picture(url: app.artwork(path, width: width * displayScale, aspect: aspect)) { image in
                    image.resizable().scaledToFill()
                } placeholder: {
                    theme.palette.surface3.color
                }
                    .frame(width: width, height: art)
                .clipShape(RoundedRectangle(cornerRadius: theme.tileRadius))
            }
            VStack(alignment: .leading, spacing: 0) {
                Text(item.title)
                    .font(theme.font(.caption).weight(.medium))
                    .foregroundStyle(theme.palette.textPrimary.color)
                if let line = item.queueLine {
                    Text(line)
                        .font(theme.font(.overline))
                        .foregroundStyle(theme.palette.textSecondary.color)
                }
            }
            .lineLimit(1)
            .padding(.vertical, theme.gap / 4)
            Spacer(minLength: 0)
        }
        // Clear of the cover, which reaches down to the names.
        .overlay(alignment: .bottom) { progress.offset(y: theme.gap / 4) }
    }

    /// How far along it is, as a line under the names.
    @ViewBuilder private var progress: some View {
        if let durationMs = app.player.durationMs, durationMs > 0 {
            let part = min(1, CGFloat(app.player.controller.state.positionMs) / CGFloat(durationMs))
            GeometryReader { proxy in
                Capsule().fill(theme.palette.surface4.color)
                Capsule().fill(theme.palette.accent.color).frame(width: proxy.size.width * part)
            }
            .frame(height: CGFloat(MultiplexTokens.Primitive.transportScrubberHeightPx) / 2)
            .accessibilityHidden(true)
        }
    }

    /// The bar floats over a phone's tab bar, so it is slimmer there than across a TV.
    #if os(iOS)
    private static let heightShare: CGFloat = 0.85
    #else
    private static let heightShare: CGFloat = 1
    #endif

    private func control(_ label: String, _ symbol: String, isOn: Bool = true, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Image(systemName: symbol)
                #if os(iOS)
                // As the player's own buttons, these fill their touch targets at every text size.
                .font(.system(size: theme.size(.caption), weight: .semibold))
                .frame(width: 36, height: 44)
                #else
                .font(theme.font(.caption).weight(.semibold))
                #endif
                .foregroundStyle(isOn ? theme.palette.textPrimary.color : theme.palette.textTertiary.color)
                .contentShape(Rectangle())
        }
        .multiplexPressStyle()
        .accessibilityLabel(label)
    }

    /// Off is the same sign, dimmed: an arrow of its own read as another Next.
    private var repeats: Bool { app.player.queue.map { $0.repeatMode != .off } ?? false }

    private var repeatSymbol: String {
        switch app.player.queue?.repeatMode {
        case .one: "repeat.1"
        case .all: "repeat"
        case .off, nil: "repeat"
        }
    }
}
#endif
