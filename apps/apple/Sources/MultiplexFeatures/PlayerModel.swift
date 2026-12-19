#if os(iOS) || os(tvOS)
import Foundation
import MultiplexCore
import MultiplexDesignTokens
import MultiplexMedia
import Observation

/// What is on screen in the player, and the music queue behind the mini-player.
@MainActor
@Observable
public final class PlayerModel {
    public enum Presentation: Equatable {
        case none
        /// Full-screen video (movies, episodes, Live TV).
        case video(MediaItem)
        /// Music keeps playing in the background behind the mini-player.
        case music(MediaItem)
    }

    public static let availableSpeeds: [Double] = [0.5, 0.75, 1.0, 1.25, 1.5, 2.0]
    static let timelineInterval = Duration.seconds(10)
    static let autoScrobbleThreshold = 0.90
    static let upNextLeadMs: UInt64 = 30_000

    public private(set) var presentation: Presentation = .none
    public private(set) var queue: MusicQueue?
    public private(set) var error: PlexError?
    public var isFullScreen = false
    public private(set) var controller: any PlaybackController
    public private(set) var playbackSpeed: Double = 1.0
    public private(set) var upNextEpisode: MediaItem?
    public var upNextDismissed = false
    public private(set) var selectedPlexAudioID: Int?
    public private(set) var selectedPlexSubtitleID: Int?
    public var isRoomActive = false

    @ObservationIgnored var server: VerifiedServer?
    @ObservationIgnored var onProgressCommitted: (@MainActor () -> Void)?
    @ObservationIgnored private let context: PlexContext
    @ObservationIgnored private let identity: ClientIdentity
    @ObservationIgnored private let tier: MultiplexTier
    @ObservationIgnored private let nowPlaying = NowPlayingBridge()
    @ObservationIgnored private var episodeQueue: [MediaItem] = []
    @ObservationIgnored private var timelineTask: Task<Void, Never>?
    @ObservationIgnored private var enrichTask: Task<Void, Never>?
    @ObservationIgnored private var didAutoScrobble = false

    init(
        context: PlexContext,
        identity: ClientIdentity,
        tier: MultiplexTier,
        backend: PlaybackBackend = PlaybackBackend.available.first ?? .avFoundation
    ) {
        self.context = context
        self.identity = identity
        self.tier = tier
        controller = PlaybackEngines.make(backend)
        controller.onEnded = { [weak self] in self?.itemEnded() }
    }

    public var current: MediaItem? {
        switch presentation {
        case .none: nil
        case let .video(item), let .music(item): item
        }
    }

    /// Intro or credits marker containing the current playback position.
    public var activeMarker: MediaMarker? {
        guard case let .video(item) = presentation, item.playable != .live else { return nil }
        return item.activeMarker(at: controller.state.positionMs)
    }

    /// Shows the Up Next card during credits or within the last 30 seconds of an episode.
    public var shouldShowUpNext: Bool {
        guard !isRoomActive, !upNextDismissed, upNextEpisode != nil, case let .video(item) = presentation, item.playable != .live else {
            return false
        }
        if activeMarker?.kind == .credits { return true }
        let durationMs = effectiveDurationMs(for: item)
        guard durationMs > 0 else { return false }
        let positionMs = controller.state.positionMs
        let remaining = durationMs > positionMs ? durationMs - positionMs : 0
        return remaining <= Self.upNextLeadMs || Double(positionMs) / Double(durationMs) >= 0.92
    }

    /// Loads a Watch Together room's item paused at the start of its timeline. The room, not
    /// personal resume state or autoplay, decides where playback is; `RoomModel` applies it.
    func prepareForRoom(_ item: MediaItem) {
        queue = nil
        episodeQueue = []
        upNextEpisode = nil
        upNextDismissed = false
        playbackSpeed = 1.0
        start(item, presentation: .video(item), resumeAtMs: 0, autoplay: false)
        isFullScreen = true
    }

    /// Plans and starts `item`. Tracks start a queue (`queue` defaults to just this track).
    public func play(_ item: MediaItem, queue tracks: [MediaItem] = [], episodeQueue episodes: [MediaItem] = []) {
        upNextDismissed = false
        if item.playable == .audio {
            episodeQueue = []
            upNextEpisode = nil
            let all = tracks.isEmpty ? [item] : tracks
            queue = MusicQueue(tracks: all, startAt: all.firstIndex { $0.ratingKey == item.ratingKey } ?? 0)
            start(item, presentation: .music(item))
            nowPlaying.attach(to: controller, onNext: { [weak self] in self?.next() }, onPrevious: { [weak self] in self?.previous() })
        } else {
            queue = nil
            episodeQueue = episodes
            upNextEpisode = Self.nextEpisode(after: item, in: episodes)
            start(item, presentation: .video(item))
            isFullScreen = true
        }
    }

    private func start(_ item: MediaItem, presentation: Presentation) {
        start(item, presentation: presentation, resumeAtMs: UInt64(max(0, item.viewOffset ?? 0)), autoplay: true)
    }

    private func start(_ item: MediaItem, presentation: Presentation, resumeAtMs: UInt64, autoplay: Bool) {
        guard let server else { return }
        timelineTask?.cancel()
        enrichTask?.cancel()
        didAutoScrobble = false
        do throws(PlexError) {
            let intent = try PlaybackPlanner.plan(
                identity: identity,
                server: server,
                item: item,
                decoder: controller.backend.decoder,
                offsetSeconds: Double(resumeAtMs) / 1000,
                viewport: (
                    width: MultiplexTokens.capabilities(for: tier).logicalWidth,
                    height: MultiplexTokens.capabilities(for: tier).logicalHeight
                )
            )
            error = nil
            self.presentation = presentation
            syncSelectedPlexStreams(from: item)
            controller.load(intent, resumeAtMs: resumeAtMs, autoplay: autoplay)
            if !isRoomActive && playbackSpeed != 1.0 {
                controller.setRate(playbackSpeed)
            }
            beginTimelineReporting(for: item)
            enrichPlaybackItem(item)
        } catch {
            self.error = error
        }
    }

    private func syncSelectedPlexStreams(from item: MediaItem) {
        selectedPlexAudioID = item.audioStreams.first(where: \.selected)?.id ?? item.audioStreams.first?.id
        selectedPlexSubtitleID = item.subtitleStreams.first(where: \.selected)?.id
    }

    private func enrichPlaybackItem(_ item: MediaItem) {
        guard let server, item.playable == .video else { return }
        let context = self.context
        let ratingKey = item.ratingKey
        let existingQueue = episodeQueue
        enrichTask = Task { [weak self] in
            if let enriched = try? await PlexLibrary.metadata(context, server, ratingKey: ratingKey, includeMarkers: true) {
                guard !Task.isCancelled, let self, self.current?.ratingKey == ratingKey else { return }
                if case .video = self.presentation {
                    self.presentation = .video(enriched)
                    self.syncSelectedPlexStreams(from: enriched)
                }
                if enriched.type == "episode", existingQueue.isEmpty, let seasonKey = enriched.parentRatingKey {
                    if let siblings = try? await PlexLibrary.children(context, server, of: seasonKey, includeMarkers: true) {
                        guard !Task.isCancelled, self.current?.ratingKey == ratingKey else { return }
                        self.episodeQueue = siblings
                        self.upNextEpisode = Self.nextEpisode(after: enriched, in: siblings)
                    }
                }
            }
        }
    }

    private static func nextEpisode(after item: MediaItem, in episodes: [MediaItem]) -> MediaItem? {
        guard item.type == "episode", let index = episodes.firstIndex(where: { $0.ratingKey == item.ratingKey }) else {
            return nil
        }
        let nextIndex = episodes.index(after: index)
        return episodes.indices.contains(nextIndex) ? episodes[nextIndex] : nil
    }

    // MARK: Timeline & Scrobble

    private func beginTimelineReporting(for item: MediaItem) {
        timelineTask?.cancel()
        guard item.playable != .live else { return }
        let ratingKey = item.ratingKey
        timelineTask = Task { [weak self] in
            while !Task.isCancelled {
                try? await Task.sleep(for: Self.timelineInterval)
                guard !Task.isCancelled, let self, self.current?.ratingKey == ratingKey else { return }
                if self.controller.state.status == .playing {
                    await self.sendTimeline(state: .playing, item: self.current ?? item)
                }
            }
        }
    }

    public func reportTimelineNow(state: TimelineState) {
        guard let item = current, item.playable != .live else { return }
        Task { [weak self] in
            await self?.sendTimeline(state: state, item: item)
        }
    }

    private func effectiveDurationMs(for item: MediaItem) -> UInt64 {
        if let playerDuration = controller.state.durationMs, playerDuration > 0 {
            return playerDuration
        }
        return UInt64(max(0, item.duration ?? 0))
    }

    private func sendTimeline(state: TimelineState, item: MediaItem) async {
        guard let server, item.playable != .live else { return }
        let durationMs = effectiveDurationMs(for: item)
        guard durationMs > 0 else { return }
        let positionMs = min(controller.state.positionMs, durationMs)
        try? await PlexLibrary.timeline(
            context,
            server,
            ratingKey: item.ratingKey,
            state: state,
            timeMs: positionMs,
            durationMs: durationMs
        )
        let progress = Double(positionMs) / Double(durationMs)
        if progress >= Self.autoScrobbleThreshold, !didAutoScrobble {
            didAutoScrobble = true
            try? await PlexLibrary.scrobble(context, server, ratingKey: item.ratingKey)
            onProgressCommitted?()
        } else if state == .stopped {
            onProgressCommitted?()
        }
    }

    // MARK: Speed, Markers, Up Next, Tracks

    public func setPlaybackSpeed(_ speed: Double) {
        guard !isRoomActive else { return }
        playbackSpeed = speed
        controller.setRate(speed)
    }

    public func skipActiveMarker() {
        guard let marker = activeMarker else { return }
        if marker.kind == .credits, marker.isFinal, upNextEpisode != nil, !isRoomActive {
            playUpNext()
            return
        }
        controller.seek(toMs: marker.endTimeOffset)
        let state: TimelineState = controller.state.status == .playing ? .playing : .paused
        reportTimelineNow(state: state)
    }

    public func playUpNext() {
        guard let next = upNextEpisode else { return }
        let remaining = episodeQueue
        reportTimelineNow(state: .stopped)
        play(next, episodeQueue: remaining)
    }

    /// Selects an AVFoundation audio track immediately.
    public func selectAVAudioTrack(id: String) {
        controller.selectAudioTrack(id: id)
    }

    /// Selects an AVFoundation subtitle track (`nil` turns subtitles off).
    public func selectAVSubtitleTrack(id: String?) {
        controller.selectSubtitleTrack(id: id)
    }

    /// Persists a Plex audio stream selection on the server and reloads at the current position.
    public func selectPlexAudioStream(_ streamID: Int) {
        guard let server, let item = current, let partID = item.firstPart?.part.id else { return }
        selectedPlexAudioID = streamID
        let resumeMs = controller.state.positionMs
        let wasPlaying = controller.state.status == .playing
        let context = self.context
        Task { [weak self] in
            try? await PlexLibrary.selectStreams(context, server, partID: partID, audioStreamID: streamID)
            guard let self, self.current?.ratingKey == item.ratingKey else { return }
            self.start(item, presentation: self.presentation, resumeAtMs: resumeMs, autoplay: wasPlaying)
        }
    }

    /// Persists a Plex subtitle stream selection (`nil` = Off, sent as `0`) and reloads at the current position.
    public func selectPlexSubtitleStream(_ streamID: Int?) {
        guard let server, let item = current, let partID = item.firstPart?.part.id else { return }
        selectedPlexSubtitleID = streamID
        let resumeMs = controller.state.positionMs
        let wasPlaying = controller.state.status == .playing
        let context = self.context
        Task { [weak self] in
            try? await PlexLibrary.selectStreams(context, server, partID: partID, subtitleStreamID: streamID ?? 0)
            guard let self, self.current?.ratingKey == item.ratingKey else { return }
            self.start(item, presentation: self.presentation, resumeAtMs: resumeMs, autoplay: wasPlaying)
        }
    }

    func clearError() { error = nil }

    public func next() {
        guard var queue, queue.advance() else { return stop() }
        self.queue = queue
        start(queue.current, presentation: .music(queue.current))
    }

    public func previous() {
        guard var queue else { return }
        queue.previous()
        self.queue = queue
        start(queue.current, presentation: .music(queue.current))
    }

    public func cycleRepeat() {
        guard var queue else { return }
        queue.repeatMode = switch queue.repeatMode {
        case .off: .all
        case .all: .one
        case .one: .off
        }
        self.queue = queue
    }

    public func stop() {
        if let item = current, item.playable != .live {
            let durationMs = effectiveDurationMs(for: item)
            let positionMs = controller.state.positionMs
            let server = self.server
            let context = self.context
            let alreadyScrobbled = didAutoScrobble
            let onCommit = onProgressCommitted
            if let server, durationMs > 0 {
                Task {
                    try? await PlexLibrary.timeline(
                        context,
                        server,
                        ratingKey: item.ratingKey,
                        state: .stopped,
                        timeMs: min(positionMs, durationMs),
                        durationMs: durationMs
                    )
                    if !alreadyScrobbled, Double(positionMs) / Double(durationMs) >= Self.autoScrobbleThreshold {
                        try? await PlexLibrary.scrobble(context, server, ratingKey: item.ratingKey)
                    }
                    onCommit?()
                }
            }
        }
        timelineTask?.cancel()
        timelineTask = nil
        enrichTask?.cancel()
        enrichTask = nil
        controller.stop()
        nowPlaying.detach()
        presentation = .none
        queue = nil
        episodeQueue = []
        upNextEpisode = nil
        upNextDismissed = false
        playbackSpeed = 1.0
        selectedPlexAudioID = nil
        selectedPlexSubtitleID = nil
        isFullScreen = false
    }

    /// Refreshes lock-screen metadata; called from the mini-player's timeline.
    public func publishNowPlaying() {
        guard case let .music(track) = presentation else { return }
        nowPlaying.update(title: track.title, artist: track.grandparentTitle, state: controller.state)
    }

    private func itemEnded() {
        if case .music = presentation {
            next()
            return
        }
        if let item = current, item.playable != .live {
            let durationMs = effectiveDurationMs(for: item)
            if !didAutoScrobble, let server {
                didAutoScrobble = true
                let context = self.context
                let onCommit = onProgressCommitted
                Task {
                    if durationMs > 0 {
                        try? await PlexLibrary.timeline(
                            context,
                            server,
                            ratingKey: item.ratingKey,
                            state: .stopped,
                            timeMs: durationMs,
                            durationMs: durationMs
                        )
                    }
                    try? await PlexLibrary.scrobble(context, server, ratingKey: item.ratingKey)
                    onCommit?()
                }
            }
        }
    }
}
#endif
