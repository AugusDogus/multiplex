#if os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import MultiplexMedia
import SwiftUI

/// Full-screen video. The picture is bare until a button is pressed; then the title sits top left,
/// the position along the bottom, and the round buttons above its right end. Down shows chapters,
/// or the next episodes.
public struct PlayerScreen: View {
    @State private var chrome = Chrome.controls
    @State private var panel: Panel?
    /// Where scrubbing has got to, before playback moves there.
    @State private var scrubMs: UInt64?
    @State private var scrubSteps = 0
    /// Counts presses, so each one restarts the wait before the controls hide.
    @State private var presses = 0
    @FocusState private var focus: Focus?
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @Environment(\.scenePhase) private var scenePhase

    private enum Chrome {
        case hidden
        case controls
        /// The controls, with chapters or episodes under them.
        case shelf
    }

    private enum Focus: Hashable {
        case picture
        case scrubber
        case button(Panel)
        case prompt
        case shelf(String)
    }

    enum Panel: String, Identifiable {
        case subtitles
        case settings
        case room
        case startRoom
        var id: String { rawValue }
    }

    /// Idle time before the controls hide. Behavioural, not a motion token.
    private static let idle = Duration.seconds(4)
    private static let scrubSettle = Duration.milliseconds(600)
    /// Scrubbing speeds up the longer it goes on: seconds per step, by how many steps came before.
    private static func scrubStepMs(after steps: Int) -> UInt64 {
        switch steps {
        case ..<5: 10_000
        case ..<12: 30_000
        default: 60_000
        }
    }

    public init() {}

    private var state: PlaybackState { app.player.controller.state }
    private var isPlaying: Bool { state.status == .playing }
    // Live comes from what the item is, never from a missing duration.
    private var isLive: Bool { app.player.current?.playable == .live }
    private var durationMs: UInt64? { app.player.durationMs }
    private var hasPrompt: Bool { prompted != nil }
    /// Which prompt is up. One can follow on another when somebody jumps.
    private var prompted: String? { showsUpNext ? "up next" : app.player.activeMarker.map { "\($0.id)" } }
    private var showsUpNext: Bool { app.player.shouldShowUpNext && app.player.upNextItem != nil }
    private var failure: Problem? { app.player.failure }

    public var body: some View {
        ZStack {
            theme.palette.canvas.color
            PlayerSurface(controller: app.player.controller)
                .accessibilityLabel(app.player.current?.title ?? "Video")
            if let text = app.player.activeSubtitleText {
                SubtitleOverlay(text: text, clearance: chrome == .hidden ? 0 : TVFrame.inset * 2)
            }
            if let failure {
                PlaybackErrorCard(problem: failure)
            } else {
                if state.status == .loading, scrubMs == nil {
                    ProgressView().accessibilityLabel("Buffering")
                }
                // Gone at once: while it faded out it would keep the focus the controls need.
                if chrome == .hidden { picture.transition(.identity) }
                controls
            }
        }
        .frame(width: TVFrame.screenWidth, height: TVFrame.screenHeight)
        .ignoresSafeArea()
        .environment(\.chromeBackdrop, state.isHDR ? .hdrVideo : .sdrVideo)
        .defaultFocus($focus, .scrubber)
        .animation(reduceMotion ? MultiplexMotion.reducedMotionFade() : .easeOut(duration: Double(MultiplexTokens.Motion.sheetMs) / 1000), value: chrome)
        .animation(MultiplexMotion.reducedMotionFade(), value: hasPrompt)
        .onPlayPauseCommand { togglePlay() }
        .onExitCommand(perform: back)
        // After the update that brings the new controls in: focus cannot move to what is not there yet.
        .task(id: Layout(chrome: chrome, prompted: prompted)) {
            switch chrome {
            case .hidden: focus = hasPrompt ? .prompt : .picture
            case .controls: if focus == nil || focus == .picture { focus = .scrubber }
            case .shelf: focus = .shelf(chapters.isEmpty ? episodes.first?.ratingKey ?? "" : chapterID(currentChapter ?? chapters[0]))
            }
        }
        .onChange(of: focus) { _, _ in presses += 1 }
        .task(id: IdleKey(presses: presses, canHide: chrome != .hidden && isPlaying && panel == nil && scrubMs == nil)) {
            guard chrome != .hidden, isPlaying, panel == nil, scrubMs == nil else { return }
            try? await Task.sleep(for: Self.idle)
            if !Task.isCancelled { hide() }
        }
        // Nothing plays in the background, and a channel left open there would keep a tuner from others.
        .onChange(of: scenePhase) { _, phase in
            if phase == .background, isLive { app.closePlayer() }
        }
        // A channel left on outlasts the listings it was opened with.
        .task(id: isLive) { if isLive { await app.keepGuideCurrent() } }
        .task(id: scrubMs) {
            guard let target = scrubMs else { return }
            try? await Task.sleep(for: Self.scrubSettle)
            guard !Task.isCancelled else { return }
            app.seek(to: target)
            scrubMs = nil
            scrubSteps = 0
        }
        .tvPanel(item: $panel) { TVPlayerPanel(panel: $0) }
        // The pages that say it otherwise are behind the player, and a room goes on in here.
        .overlay(alignment: .top) {
            if app.room.isActive || app.room.notMade != nil { NoticeBanner().frame(maxWidth: TVFrame.panel * 1.5).padding(.top, TVFrame.inset) }
        }
    }

    private struct Layout: Equatable {
        let chrome: Chrome
        let prompted: String?
    }

    private struct IdleKey: Equatable {
        let presses: Int
        let canHide: Bool
    }

    // MARK: Buttons

    /// Holds focus while the controls are hidden, so every press reaches the player.
    private var picture: some View {
        Button { togglePlay() } label: { Color.clear.contentShape(Rectangle()) }
            .buttonStyle(TVBareStyle())
            .focused($focus, equals: .picture)
            .onMoveCommand { direction in
                show()
                if direction == .left || direction == .right { scrub(direction) }
            }
            .accessibilityLabel("Show controls")
    }

    private func show() {
        if chrome != .controls { focus = nil }
        chrome = .controls
        presses += 1
    }

    private func hide() {
        chrome = .hidden
    }

    private func togglePlay() {
        app.togglePlay()
        if chrome == .hidden { show() } else { presses += 1 }
    }

    /// Back undoes one thing at a time: scrubbing, the shelf, the controls, then the player. A room
    /// stays open behind it.
    private func back() {
        if scrubMs != nil {
            scrubMs = nil
            scrubSteps = 0
        } else if chrome == .shelf {
            show()
        } else if chrome == .controls, isPlaying {
            hide()
        } else {
            app.closePlayer()
        }
    }

    private func scrub(_ direction: MoveCommandDirection) {
        if isLive {
            presses += 1
            if let target = app.player.skipTarget(back: direction == .left) { app.seek(to: target) }
            return
        }
        guard let durationMs else { return }
        let from = scrubMs ?? state.positionMs
        let step = Self.scrubStepMs(after: scrubSteps)
        scrubSteps += 1
        presses += 1
        scrubMs = direction == .left ? from - min(from, step) : min(durationMs, from + step)
    }

    // MARK: Controls

    private var controls: some View {
        VStack(alignment: .leading, spacing: theme.gap) {
            if chrome != .hidden { titles.transition(.opacity) }
            Spacer(minLength: 0)
            HStack(alignment: .bottom, spacing: theme.gap / 2) {
                Spacer(minLength: 0)
                prompt
                if chrome == .controls { buttons.transition(.opacity) }
            }
            .focusSection()
            if chrome != .hidden { position.transition(.opacity) }
            if chrome == .shelf {
                shelf.transition(.move(edge: .bottom).combined(with: .opacity))
            }
        }
        .padding(.vertical, TVFrame.safe)
        .background {
            if chrome != .hidden { scrim.transition(.opacity) }
        }
    }

    private var scrim: some View {
        let canvas = theme.palette.canvas.color
        let strong = canvas.opacity(MultiplexTokens.Primitive.heroScrimOpacity)
        return LinearGradient(
            stops: [
                .init(color: strong, location: 0),
                .init(color: canvas.opacity(0), location: 0.3),
                .init(color: canvas.opacity(0), location: chrome == .shelf ? 0.35 : 0.6),
                .init(color: strong, location: 1),
            ],
            startPoint: .top,
            endPoint: .bottom
        )
        .allowsHitTesting(false)
    }

    private var titles: some View {
        HStack(alignment: .top) {
            if isLive {
                LiveClock { now in
                    let live = app.liveTitle(at: now)
                    titleBlock(live.title, detail: live.detail)
                }
            } else {
                titleBlock(app.player.current?.detailTitle ?? "", detail: subtitle)
            }
            Spacer()
            if app.room.isActive { TVSyncChip() }
        }
        .padding(.horizontal, TVFrame.inset)
    }

    private func titleBlock(_ title: String, detail: String?) -> some View {
        // Close together: a gap put the second line on the edge of a wide film's picture.
        VStack(alignment: .leading, spacing: 0) {
            Text(title)
                .font(theme.font(.title))
                .foregroundStyle(theme.palette.textPrimary.color)
            if let detail {
                Text(detail)
                    .font(theme.font(.caption))
                    .foregroundStyle(theme.palette.textSecondary.color)
            }
        }
        .lineLimit(1)
        .accessibilityElement(children: .combine)
    }

    private var subtitle: String? {
        guard let item = app.player.current else { return nil }
        if item.type == "episode" { return [item.episodeCode, item.title].compactMap { $0 }.joined(separator: " · ") }
        return item.detailSubtitle ?? item.heroMetadataLine
    }

    @ViewBuilder private var prompt: some View {
        if showsUpNext, let next = app.player.upNextItem {
            UpNextCard(
                episode: next,
                countdownSeconds: app.upNextCountdown,
                isOpening: app.room.goingOn.isOpening,
                onPlay: { app.player.playUpNext() },
                onDismiss: { app.player.dismissUpNext(); if chrome == .hidden { focus = .picture } }
            )
            .focused($focus, equals: .prompt)
            .padding(.trailing, chrome == .controls ? 0 : TVFrame.inset)
        } else if let marker = app.player.activeMarker {
            SkipMarkerPill(marker: marker) { app.skipActiveMarker() }
                .focused($focus, equals: .prompt)
                .onMoveCommand { _ in if chrome == .hidden { show() } }
                .padding(.trailing, chrome == .controls ? 0 : TVFrame.inset)
        }
    }

    private var buttons: some View {
        HStack(spacing: theme.gap / 2) {
            if hasSubtitles {
                button(.subtitles, "Subtitles", "captions.bubble")
            }
            // Right before the settings, as in every app.
            if app.room.isActive {
                button(.room, WatchTogetherCopy.title, "person.2.fill")
            } else if app.player.hasMatchingPlaybackServer, app.player.current?.playable == .video {
                button(.startRoom, WatchTogetherCopy.title, "person.2.fill")
            }
            button(.settings, "Settings", "slider.horizontal.3")
        }
        .buttonStyle(TVActionStyle())
        .padding(.trailing, TVFrame.inset)
    }

    private func button(_ target: Panel, _ title: String, _ symbol: String) -> some View {
        Button(title, systemImage: symbol) { panel = target }
            .focused($focus, equals: .button(target))
    }

    private var hasSubtitles: Bool {
        !state.subtitleTracks.isEmpty || app.player.current?.subtitleStreams.isEmpty == false
    }

    private var position: some View {
        HStack(spacing: theme.gap) {
            Image(systemName: state.isUnderWay ? "pause.fill" : "play.fill")
                .font(theme.font(.body))
                .foregroundStyle(theme.palette.textPrimary.color)
                .frame(width: theme.gap)
                .accessibilityHidden(true)
            Button { togglePlay() } label: {
                if isLive {
                    LiveClock { now in TVScrubber(reading: .live(app.liveProgress(at: now)), isScrubbing: false) }
                } else {
                    TVScrubber(reading: .title(positionMs: scrubMs ?? state.positionMs, durationMs: durationMs ?? 0), isScrubbing: scrubMs != nil)
                }
            }
            .buttonStyle(TVBareStyle())
            .focused($focus, equals: .scrubber)
            .onMoveCommand { direction in
                switch direction {
                case .left, .right: scrub(direction)
                case .down: openShelf()
                case .up: presses += 1
                @unknown default: break
                }
            }
            .accessibilityLabel(state.isUnderWay ? "Pause" : "Play")
        }
        .padding(.horizontal, TVFrame.inset)
        .focusSection()
    }

    // MARK: Chapters and episodes

    private func openShelf() {
        guard !chapters.isEmpty || !episodes.isEmpty else { return }
        chrome = .shelf
    }

    private var chapters: [MediaChapter] { app.player.current?.chapters ?? [] }
    private var currentChapter: MediaChapter? { chapters.last { $0.startMs <= state.positionMs } }
    private func chapterID(_ chapter: MediaChapter) -> String { "chapter-\(chapter.startMs)" }

    /// What follows in the season. A room plays only its own title.
    private var episodes: [MediaItem] {
        let queue = app.player.episodeQueue
        guard !app.room.isActive, let index = queue.firstIndex(where: { $0.ratingKey == app.player.current?.ratingKey }) else { return [] }
        return Array(queue[(index + 1)...])
    }

    private var shelf: some View {
        VStack(alignment: .leading, spacing: theme.gap / 2) {
            Text(chapters.isEmpty ? "Next Episodes" : "Chapters")
                .font(theme.font(.body).weight(.bold))
                .foregroundStyle(theme.palette.textPrimary.color)
                .padding(.leading, TVFrame.inset)
            ScrollView(.horizontal) {
                LazyHStack(alignment: .top, spacing: TVFrame.gap) {
                    if chapters.isEmpty {
                        ForEach(episodes) { episode in
                            tile(
                                episode.title, detail: episode.episodeListLabel, art: episode.thumb ?? episode.backdropPath
                            ) { app.play(episode, episodeQueue: app.player.episodeQueue) }
                                .focused($focus, equals: .shelf(episode.ratingKey))
                        }
                    } else {
                        ForEach(chapters) { chapter in
                            tile(chapter.label, detail: PlaybackClock.text(chapter.startMs), art: chapter.thumb) {
                                app.seek(to: chapter.startMs)
                                show()
                            }
                            .focused($focus, equals: .shelf(chapterID(chapter)))
                        }
                    }
                }
            }
            .scrollIndicators(.hidden)
            .scrollClipDisabled()
            .contentMargins(.horizontal, TVFrame.inset, for: .scrollContent)
            .focusSection()
        }
        .onMoveCommand { if $0 == .up { show() } }
    }

    private func tile(_ title: String, detail: String, art: String?, action: @escaping () -> Void) -> some View {
        TVTile(
            label: title,
            artwork: app.artwork(art, width: TVFrame.still, aspect: MultiplexTile.Shape.still.aspect),
            shape: .still,
            width: TVFrame.poster * 1.3,
            caption: TVCaption(title: title, detail: detail),
            action: action
        )
    }
}

/// A control that draws its own focus.
struct TVBareStyle: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View { configuration.label }
}

/// The position bar with elapsed and remaining time under it. It thickens while it has focus.
struct TVScrubber: View {
    enum Reading {
        case title(positionMs: UInt64, durationMs: UInt64)
        case live(LiveProgress)
    }

    let reading: Reading
    let isScrubbing: Bool
    @Environment(\.isFocused) private var isFocused
    @Environment(\.multiplexTheme) private var theme

    private var isLive: Bool { if case .live = reading { true } else { false } }

    private var fraction: CGFloat {
        switch reading {
        case let .title(positionMs, durationMs): durationMs == 0 ? 0 : min(1, CGFloat(positionMs) / CGFloat(durationMs))
        // Without the program's times there is nothing to measure, so the bar is full.
        case let .live(progress): CGFloat(progress.fraction ?? 1)
        }
    }

    var body: some View {
        let thin = CGFloat(MultiplexTokens.Primitive.transportScrubberHeightPx)
        let height = isFocused ? thin * 3 : thin * 1.5
        VStack(spacing: theme.gap / 3) {
            GeometryReader { proxy in
                ZStack(alignment: .leading) {
                    Capsule().fill(theme.palette.textPrimary.color.opacity(0.25))
                    Capsule()
                        .fill(isLive ? theme.palette.live.color : theme.palette.textPrimary.color)
                        .frame(width: max(height, proxy.size.width * fraction))
                }
                .frame(height: height)
                .frame(maxHeight: .infinity)
            }
            .frame(height: thin * 3)
            HStack {
                switch reading {
                case let .title(positionMs, durationMs):
                    Text(PlaybackClock.text(positionMs))
                        .foregroundStyle(isScrubbing ? theme.palette.textPrimary.color : theme.palette.textSecondary.color)
                    Spacer()
                    Text("−\(PlaybackClock.text(durationMs > positionMs ? durationMs - positionMs : 0))")
                        .foregroundStyle(theme.palette.textSecondary.color)
                case let .live(progress):
                    Text(progress.label).foregroundStyle(theme.palette.live.color)
                    Spacer()
                    if let left = progress.remaining { Text(left).foregroundStyle(theme.palette.textSecondary.color) }
                }
            }
            .font(theme.font(.overline).weight(.semibold).monospacedDigit())
        }
        .animation(MultiplexMotion.press, value: isFocused)
        .accessibilityElement(children: .combine)
    }
}

/// How the room is doing, top right while the controls show.
private struct TVSyncChip: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        if let (text, symbol, color) = content {
            Label(text, systemImage: symbol)
                .font(theme.font(.overline).weight(.semibold))
                .foregroundStyle(color)
                .padding(.horizontal, theme.gap * 0.75)
                .frame(height: TVFrame.tabHeight)
                .multiplexGlass(in: Capsule())
        }
    }

    private var content: (String, String, Color)? {
        let here = app.roomSeats.count
        return switch app.room.shownSync {
        case .solo: nil
        case .inSync: ("\(WatchTogetherCopy.inSync) · \(here)", "person.2.fill", theme.palette.syncActive.color)
        case let .correcting(rate):
            (rate >= 1 ? WatchTogetherCopy.catchingUp : WatchTogetherCopy.easingBack, "arrow.triangle.2.circlepath", theme.palette.warning.color)
        case .gathering: (WatchTogetherCopy.gathering, "person.2.fill", theme.palette.textSecondary.color)
        case .reconnecting: (WatchTogetherCopy.reconnecting, "arrow.triangle.2.circlepath", theme.palette.warning.color)
        case .disconnected: (WatchTogetherCopy.disconnected(reason: nil), "wifi.exclamationmark", theme.palette.offline.color)
        }
    }
}

/// The player's side panels. A choice inside Settings replaces the panel's content; Back returns.
private struct TVPlayerPanel: View {
    let panel: PlayerScreen.Panel
    @State private var setting: Setting?
    @State private var isInviting = false
    @Environment(AppModel.self) private var app
    @Environment(\.dismiss) private var dismiss
    @Environment(\.multiplexTheme) private var theme

    private enum Setting: String, CaseIterable, Identifiable {
        case quality = "Quality"
        case subtitles = "Subtitles"
        case audio = "Audio"
        case speed = "Speed"
        var id: String { rawValue }
    }

    var body: some View {
        switch panel {
        case .subtitles:
            TVPanel(title: Setting.subtitles.rawValue, note: app.player.subtitleLoss) { subtitles }
        case .settings:
            TVPanel(title: setting?.rawValue ?? "Settings", note: setting == .subtitles ? app.player.subtitleLoss : nil) {
                switch setting {
                case nil: settings
                case .quality: quality
                case .subtitles: subtitles
                case .audio: audio
                case .speed: speed
                }
            }
            .onBack(when: setting != nil) { setting = nil }
        case .startRoom:
            if let item = app.player.current {
                TVFriendPanel(
                    title: WatchTogetherCopy.title, detail: item.detailTitle,
                    confirm: { WatchTogetherCopy.createRoom(inviting: $0) }, allowsNobody: true
                ) { friends in Task { await app.room.goOnTogether(inviting: friends) } }
            }
        case .room:
            if isInviting {
                TVFriendPanel(
                    title: WatchTogetherCopy.inviteFriends, detail: app.room.room?.title,
                    confirm: { WatchTogetherCopy.sendInvites(count: $0) }, allowsNobody: false
                ) { friends in Task { await app.room.invite(friends) } }
            } else {
                TVPanel(title: WatchTogetherCopy.title, detail: app.room.room?.title) { room }
            }
        }
    }

    // MARK: Settings

    private var available: [Setting] {
        let isLive = app.player.current?.playable == .live
        return Setting.allCases.filter { setting in
            switch setting {
            case .quality: !isLive && app.player.hasMatchingPlaybackServer
            case .subtitles: !subtitleChoices.isEmpty
            case .audio: !audioChoices.isEmpty
            // Everyone in a room plays at the same speed.
            case .speed: !isLive && !app.room.isActive
            }
        }
    }

    @ViewBuilder private var settings: some View {
        @Bindable var player = app.player
        ForEach(available) { option in
            TVPanelRow(title: option.rawValue, detail: value(of: option)) { setting = option }
            if option == .subtitles, let loss = app.player.subtitleLoss {
                TVPanelNote(text: loss).padding(.bottom, theme.gap / 4)
            }
        }
        if app.player.current?.type == "episode", app.player.current?.playable != .live {
            TVPanelRow(title: "Auto Play", detail: player.autoPlaysNextEpisode ? "On" : "Off") { player.autoPlaysNextEpisode.toggle() }
        }
    }

    private func value(of setting: Setting) -> String {
        switch setting {
        case .quality: app.player.quality.shortLabel
        case .subtitles: subtitleChoices.first(where: \.isSelected)?.title ?? "None"
        case .audio: audioChoices.first(where: \.isSelected)?.title ?? "Default"
        case .speed: PlaybackSpeed.label(app.player.playbackSpeed)
        }
    }

    private var quality: some View {
        ForEach(PlaybackQuality.allCases) { option in
            TVPanelRow(title: option.label, isSelected: option == app.player.quality) {
                app.player.setQuality(option)
                dismiss()
            }
        }
    }

    private var speed: some View {
        ForEach(PlayerModel.availableSpeeds, id: \.self) { speed in
            TVPanelRow(title: PlaybackSpeed.label(speed), isSelected: speed == app.player.playbackSpeed) {
                app.player.setPlaybackSpeed(speed)
                dismiss()
            }
        }
    }

    // MARK: Tracks

    /// A track to choose, from Plex's own list or, without one, from the player's.
    private struct Track: Identifiable {
        let id: String
        let title: String
        let detail: String?
        let isSelected: Bool
        let choose: () -> Void
    }

    private var audioChoices: [Track] {
        let player = app.player
        let streams = player.hasMatchingPlaybackServer ? player.current?.audioStreams ?? [] : []
        guard streams.isEmpty else {
            let names = MediaStream.trackPresentations(for: streams)
            return streams.map { stream in
                Track(
                    id: "\(stream.id)", title: names[stream.id]?.title ?? stream.label, detail: names[stream.id]?.detail,
                    isSelected: player.selectedPlexAudioID == stream.id
                ) { player.selectPlexAudioStream(stream.id) }
            }
        }
        return player.controller.state.audioTracks.map { track in
            Track(id: track.id, title: track.displayName, detail: nil, isSelected: track.isSelected) { player.selectAVAudioTrack(id: track.id) }
        }
    }

    private var subtitleChoices: [Track] {
        let player = app.player
        let streams = player.hasMatchingPlaybackServer ? player.current?.subtitleStreams ?? [] : []
        guard streams.isEmpty else {
            let names = MediaStream.trackPresentations(for: streams)
            return streams.map { stream in
                Track(
                    id: "\(stream.id)", title: names[stream.id]?.title ?? stream.label, detail: names[stream.id]?.detail,
                    isSelected: player.selectedPlexSubtitleID == stream.id
                ) { player.selectPlexSubtitleStream(stream.id) }
            }
        }
        return player.controller.state.subtitleTracks.map { track in
            Track(id: track.id, title: track.displayName, detail: nil, isSelected: track.isSelected) { player.selectAVSubtitleTrack(id: track.id) }
        }
    }

    private var audio: some View { rows(audioChoices) }

    @ViewBuilder private var subtitles: some View {
        TVPanelRow(title: "None", isSelected: !subtitleChoices.contains(where: \.isSelected)) {
            if app.player.hasMatchingPlaybackServer, app.player.current?.subtitleStreams.isEmpty == false {
                app.player.selectPlexSubtitleStream(nil)
            } else {
                app.player.selectAVSubtitleTrack(id: nil)
            }
            dismiss()
        }
        rows(subtitleChoices)
    }

    private func rows(_ tracks: [Track]) -> some View {
        ForEach(tracks) { track in
            TVPanelRow(title: track.title, detail: track.detail, isSelected: track.isSelected) {
                track.choose()
                dismiss()
            }
        }
    }

    // MARK: Room

    @ViewBuilder private var room: some View {
        if let start = app.startRoom {
            TVPanelRow(title: WatchTogetherCopy.start, symbol: "play.fill") {
                start()
                dismiss()
            }
        }
        if case .disconnected = app.room.link {
            TVPanelRow(title: WatchTogetherCopy.reconnect, symbol: "arrow.clockwise") { Task { await app.room.reconnect() } }
        }
        if app.room.isHost {
            TVPanelRow(title: WatchTogetherCopy.inviteFriends, symbol: "person.badge.plus") { isInviting = true }
        }
        TVPanelRow(title: WatchTogetherCopy.leave, symbol: "rectangle.portrait.and.arrow.right") {
            app.leaveRoom()
            dismiss()
        }
        ForEach(app.roomSeats) { seat in
            HStack(spacing: theme.gap / 2) {
                PersonAvatar(name: seat.name, url: seat.photo, size: theme.gap * 1.5)
                Text(seat.name).font(theme.font(.caption)).foregroundStyle(theme.palette.textPrimary.color)
                Spacer(minLength: 0)
                if seat.isHost { Text("Host").font(theme.font(.overline)).foregroundStyle(theme.palette.textSecondary.color) }
            }
            .padding(.horizontal, theme.gap * 0.75)
            .frame(minHeight: TVFrame.menuItem)
            .accessibilityElement(children: .combine)
        }
    }
}
#endif
