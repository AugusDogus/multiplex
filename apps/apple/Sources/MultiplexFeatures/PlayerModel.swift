#if os(iOS) || os(tvOS)
import Foundation
import MultiplexCore
import MultiplexDesignTokens
import MultiplexMedia
import Observation
import os

private struct TimelineSnapshot: Sendable {
    let item: MediaItem
    let positionMs: UInt64
    let durationMs: UInt64
    let alreadyScrobbled: Bool
}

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
    static let upNextPostEndCountdownSeconds = 10
    static let noticeCooldown = Duration.seconds(30)

    public private(set) var presentation: Presentation = .none
    public private(set) var queue: MusicQueue?
    public private(set) var error: PlexError?
    public var isFullScreen = false
    public private(set) var controller: any PlaybackController
    public private(set) var playbackSpeed: Double = 1.0
    public private(set) var quality: PlaybackQuality = .original
    public private(set) var upNextEpisode: MediaItem?
    public var upNextDismissed = false
    public private(set) var upNextPostEndRemaining: Int?
    public private(set) var selectedPlexAudioID: Int?
    public private(set) var selectedPlexSubtitleID: Int?
    public private(set) var sidecarSubtitles: SubtitleTrack?
    public private(set) var isBurningSubtitles = false
    public var isRoomActive = false

    @ObservationIgnored var server: VerifiedServer?
    @ObservationIgnored weak var downloads: DownloadsManager?
    @ObservationIgnored var onProgressCommitted: (@MainActor () -> Void)?
    @ObservationIgnored var onNotice: (@MainActor (String) -> Void)?
    @ObservationIgnored var onSeek: (@MainActor (UInt64) -> Void)?
    @ObservationIgnored private let context: PlexContext
    @ObservationIgnored private let identity: ClientIdentity
    @ObservationIgnored private let tier: MultiplexTier
    @ObservationIgnored private let nowPlaying = NowPlayingBridge()
    @ObservationIgnored private var episodeQueue: [MediaItem] = []
    @ObservationIgnored private var upNextEpisodeQueue: [MediaItem] = []
    @ObservationIgnored private var timelineTask: Task<Void, Never>?
    @ObservationIgnored private var enrichTask: Task<Void, Never>?
    @ObservationIgnored private var subtitleTask: Task<Void, Never>?
    @ObservationIgnored private var upNextCountdownTask: Task<Void, Never>?
    @ObservationIgnored private var didAutoScrobble = false
    @ObservationIgnored private var lastNoticeKey: String?
    @ObservationIgnored private var lastNoticeAt: ContinuousClock.Instant?
    private static let log = Logger(subsystem: "gg.multiplex", category: "PlayerModel")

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

    /// Active client-side WebVTT/SRT subtitle text for the current playback position.
    public var activeSubtitleText: String? {
        sidecarSubtitles?.activeText(at: controller.state.positionMs)
    }

    /// Intro or credits marker containing the current playback position.
    public var activeMarker: MediaMarker? {
        guard case let .video(item) = presentation, item.playable != .live else { return nil }
        return item.activeMarker(at: controller.state.positionMs)
    }

    /// Remaining seconds shown in the Up Next countdown badge.
    public var upNextCountdownSeconds: Int? {
        guard shouldShowUpNext else { return nil }
        if let postEnd = upNextPostEndRemaining {
            return max(0, postEnd)
        }
        guard case let .video(item) = presentation else { return nil }
        let durationMs = effectiveDurationMs(for: item)
        guard durationMs > 0 else { return nil }
        let positionMs = controller.state.positionMs
        let remainingMs = durationMs > positionMs ? durationMs - positionMs : 0
        return Int((Double(remainingMs) / 1000.0).rounded(.up))
    }

    /// Shows the Up Next card during credits, within the last 30 seconds, or right after ending.
    public var shouldShowUpNext: Bool {
        guard !isRoomActive, !upNextDismissed, upNextEpisode != nil, case let .video(item) = presentation, item.playable != .live else {
            return false
        }
        if upNextPostEndRemaining != nil || controller.state.status == .ended {
            return true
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
        if let previous = snapshotCurrentTimeline(), previous.item.ratingKey != item.ratingKey {
            flushStopped(previous)
        }
        cancelUpNextCountdown()
        queue = nil
        episodeQueue = []
        upNextEpisodeQueue = []
        upNextEpisode = nil
        upNextDismissed = false
        playbackSpeed = 1.0
        isBurningSubtitles = false
        sidecarSubtitles = nil
        start(item, presentation: .video(item), resumeAtMs: 0, autoplay: false)
        isFullScreen = true
    }

    /// Plans and starts `item`. Tracks start a queue (`queue` defaults to just this track).
    public func play(_ item: MediaItem, queue tracks: [MediaItem] = [], episodeQueue episodes: [MediaItem] = []) {
        if let previous = snapshotCurrentTimeline(), previous.item.ratingKey != item.ratingKey {
            flushStopped(previous)
        }
        cancelUpNextCountdown()
        upNextDismissed = false
        isBurningSubtitles = false
        sidecarSubtitles = nil
        if item.playable == .audio {
            episodeQueue = []
            upNextEpisodeQueue = []
            upNextEpisode = nil
            let all = tracks.isEmpty ? [item] : tracks
            queue = MusicQueue(tracks: all, startAt: all.firstIndex { $0.ratingKey == item.ratingKey } ?? 0)
            start(item, presentation: .music(item))
            nowPlaying.attach(to: controller, onNext: { [weak self] in self?.next() }, onPrevious: { [weak self] in self?.previous() })
        } else {
            queue = nil
            episodeQueue = episodes
            let nextInSeason = Self.nextEpisode(after: item, in: episodes)
            upNextEpisode = nextInSeason
            upNextEpisodeQueue = nextInSeason != nil ? episodes : []
            start(item, presentation: .video(item))
            isFullScreen = true
        }
    }

    private func start(_ item: MediaItem, presentation: Presentation) {
        start(item, presentation: presentation, resumeAtMs: UInt64(max(0, item.viewOffset ?? 0)), autoplay: true)
    }

    private func start(_ item: MediaItem, presentation: Presentation, resumeAtMs: UInt64, autoplay: Bool) {
        timelineTask?.cancel()
        enrichTask?.cancel()
        subtitleTask?.cancel()
        didAutoScrobble = false

        // Offline downloaded file takes priority and works without network connectivity.
        if let localURL = downloads?.localFileURL(for: item.ratingKey), !isBurningSubtitles, !quality.forceTranscode {
            let mediaKind: PlaybackMedia = item.playable == .audio ? .audio : .video
            let intent = PlaybackIntent.direct(url: localURL, media: mediaKind, container: localURL.pathExtension.lowercased())
            error = nil
            self.presentation = presentation
            syncSelectedPlexStreams(from: item)
            controller.load(intent, resumeAtMs: resumeAtMs, autoplay: autoplay)
            if !isRoomActive && playbackSpeed != 1.0 {
                controller.setRate(playbackSpeed)
            }
            beginTimelineReporting(for: item)
            enrichPlaybackItem(item)
            return
        }

        guard let server else { return }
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
                ),
                quality: quality,
                burnSubtitles: isBurningSubtitles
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
            let enriched: MediaItem
            do throws(PlexError) {
                enriched = try await PlexLibrary.metadata(context, server, ratingKey: ratingKey, includeMarkers: true)
            } catch {
                guard !Task.isCancelled, let self else { return }
                Self.log.error("Metadata enrichment failed for \(ratingKey, privacy: .public): \(error.description, privacy: .public)")
                return
            }

            guard !Task.isCancelled, let self, self.current?.ratingKey == ratingKey else { return }
            if case .video = self.presentation {
                self.presentation = .video(enriched)
                self.syncSelectedPlexStreams(from: enriched)
                if let subID = self.selectedPlexSubtitleID,
                   let stream = enriched.subtitleStreams.first(where: { $0.id == subID }),
                   stream.isSidecarTextSubtitle,
                   let key = stream.key,
                   self.sidecarSubtitles?.streamID != subID {
                    self.loadSidecarSubtitle(streamID: subID, key: key, server: server)
                }
            }

            guard enriched.type == "episode" else { return }
            var currentSeasonEpisodes = existingQueue
            if currentSeasonEpisodes.isEmpty, let seasonKey = enriched.parentRatingKey {
                do throws(PlexError) {
                    currentSeasonEpisodes = try await PlexLibrary.children(context, server, of: seasonKey, includeMarkers: true)
                } catch {
                    if !Task.isCancelled {
                        Self.log.error("Failed to load season episodes for \(seasonKey, privacy: .public): \(error.description, privacy: .public)")
                    }
                }
            }

            guard !Task.isCancelled, self.current?.ratingKey == ratingKey else { return }
            if !currentSeasonEpisodes.isEmpty {
                self.episodeQueue = currentSeasonEpisodes
            }

            if let nextInSeason = Self.nextEpisode(after: enriched, in: currentSeasonEpisodes) {
                self.upNextEpisode = nextInSeason
                self.upNextEpisodeQueue = currentSeasonEpisodes
                return
            }

            // Cross-season Up Next: when finishing the last episode of Season N, look up Season N+1 Episode 1.
            await self.resolveNextSeasonFirstEpisode(after: enriched, context: context, server: server)
        }
    }

    private func resolveNextSeasonFirstEpisode(after episode: MediaItem, context: PlexContext, server: VerifiedServer) async {
        guard let showKey = episode.grandparentRatingKey else { return }
        let ratingKey = episode.ratingKey
        let seasons: [MediaItem]
        do throws(PlexError) {
            seasons = try await PlexLibrary.children(context, server, of: showKey, includeMarkers: false)
        } catch {
            if !Task.isCancelled {
                Self.log.error("Failed to load show seasons for \(showKey, privacy: .public): \(error.description, privacy: .public)")
            }
            return
        }
        guard !Task.isCancelled, current?.ratingKey == ratingKey else { return }

        let orderedSeasons = seasons
            .filter { $0.type == "season" }
            .sorted { ($0.index ?? Int.max) < ($1.index ?? Int.max) }

        let nextSeason: MediaItem?
        if let parentKey = episode.parentRatingKey,
           let currentIdx = orderedSeasons.firstIndex(where: { $0.ratingKey == parentKey }) {
            let candidateIdx = orderedSeasons.index(after: currentIdx)
            nextSeason = orderedSeasons.indices.contains(candidateIdx) ? orderedSeasons[candidateIdx] : nil
        } else if let currentSeasonIndex = episode.parentIndex {
            nextSeason = orderedSeasons.first { ($0.index ?? -1) > currentSeasonIndex }
        } else {
            nextSeason = nil
        }

        guard let nextSeason else { return }
        let nextEpisodes: [MediaItem]
        do throws(PlexError) {
            nextEpisodes = try await PlexLibrary.children(context, server, of: nextSeason.ratingKey, includeMarkers: true)
        } catch {
            if !Task.isCancelled {
                Self.log.error("Failed to load next season episodes for \(nextSeason.ratingKey, privacy: .public): \(error.description, privacy: .public)")
            }
            return
        }
        guard !Task.isCancelled, current?.ratingKey == ratingKey else { return }
        if let firstEpisode = nextEpisodes.first {
            upNextEpisode = firstEpisode
            upNextEpisodeQueue = nextEpisodes
        }
    }

    private static func nextEpisode(after item: MediaItem, in episodes: [MediaItem]) -> MediaItem? {
        guard item.type == "episode", let index = episodes.firstIndex(where: { $0.ratingKey == item.ratingKey }) else {
            return nil
        }
        let nextIndex = episodes.index(after: index)
        return episodes.indices.contains(nextIndex) ? episodes[nextIndex] : nil
    }

    // MARK: Timeline & Scrobble (zero swallowed errors)

    private func beginTimelineReporting(for item: MediaItem) {
        timelineTask?.cancel()
        guard item.playable != .live else { return }
        let ratingKey = item.ratingKey
        timelineTask = Task { [weak self] in
            while !Task.isCancelled {
                do {
                    try await Task.sleep(for: Self.timelineInterval)
                } catch {
                    return
                }
                guard !Task.isCancelled, let self, self.current?.ratingKey == ratingKey else { return }
                if self.controller.state.status == .playing, let snapshot = self.snapshotCurrentTimeline() {
                    await self.sendTimeline(state: .playing, snapshot: snapshot)
                }
            }
        }
    }

    public func reportTimelineNow(state: TimelineState) {
        guard let snapshot = snapshotCurrentTimeline() else { return }
        Task { [weak self] in
            await self?.sendTimeline(state: state, snapshot: snapshot)
        }
    }

    private func effectiveDurationMs(for item: MediaItem) -> UInt64 {
        if let playerDuration = controller.state.durationMs, playerDuration > 0 {
            return playerDuration
        }
        return UInt64(max(0, item.duration ?? 0))
    }

    private func snapshotCurrentTimeline() -> TimelineSnapshot? {
        guard let item = current, item.playable != .live else { return nil }
        let durationMs = effectiveDurationMs(for: item)
        guard durationMs > 0 else { return nil }
        return TimelineSnapshot(
            item: item,
            positionMs: min(controller.state.positionMs, durationMs),
            durationMs: durationMs,
            alreadyScrobbled: didAutoScrobble
        )
    }

    private func flushStopped(_ snapshot: TimelineSnapshot) {
        guard let server else { return }
        let context = self.context
        let onCommit = onProgressCommitted
        Task { [weak self] in
            do throws(PlexError) {
                try await PlexLibrary.timeline(
                    context,
                    server,
                    ratingKey: snapshot.item.ratingKey,
                    state: .stopped,
                    timeMs: snapshot.positionMs,
                    durationMs: snapshot.durationMs
                )
            } catch {
                self?.reportNonFatal(
                    error,
                    key: "timeline-\(snapshot.item.ratingKey)",
                    userMessage: "Could not save playback progress for \"\(snapshot.item.title)\" on \(server.name)."
                )
            }
            let progress = Double(snapshot.positionMs) / Double(snapshot.durationMs)
            if !snapshot.alreadyScrobbled, progress >= Self.autoScrobbleThreshold {
                do throws(PlexError) {
                    try await PlexLibrary.scrobble(context, server, ratingKey: snapshot.item.ratingKey)
                } catch {
                    self?.reportNonFatal(
                        error,
                        key: "scrobble-\(snapshot.item.ratingKey)",
                        userMessage: "Could not mark \"\(snapshot.item.title)\" as watched on \(server.name)."
                    )
                }
            }
            onCommit?()
        }
    }

    private func sendTimeline(state: TimelineState, snapshot: TimelineSnapshot) async {
        guard let server else { return }
        do throws(PlexError) {
            try await PlexLibrary.timeline(
                context,
                server,
                ratingKey: snapshot.item.ratingKey,
                state: state,
                timeMs: snapshot.positionMs,
                durationMs: snapshot.durationMs
            )
        } catch {
            reportNonFatal(
                error,
                key: "timeline-\(snapshot.item.ratingKey)",
                userMessage: "Could not sync playback progress with \(server.name). Playback continues normally."
            )
            return
        }

        let progress = Double(snapshot.positionMs) / Double(snapshot.durationMs)
        if progress >= Self.autoScrobbleThreshold, !didAutoScrobble, current?.ratingKey == snapshot.item.ratingKey {
            do throws(PlexError) {
                try await PlexLibrary.scrobble(context, server, ratingKey: snapshot.item.ratingKey)
                didAutoScrobble = true
                onProgressCommitted?()
            } catch {
                reportNonFatal(
                    error,
                    key: "scrobble-\(snapshot.item.ratingKey)",
                    userMessage: "Could not mark \"\(snapshot.item.title)\" as watched on \(server.name)."
                )
            }
        } else if state == .stopped {
            onProgressCommitted?()
        }
    }

    private func reportNonFatal(_ error: PlexError, key: String, userMessage: String) {
        if case .cancelled = error { return }
        Self.log.error("\(key, privacy: .public): \(error.description, privacy: .public)")
        let now = ContinuousClock.now
        if lastNoticeKey == key, let lastAt = lastNoticeAt, now - lastAt < Self.noticeCooldown {
            return
        }
        lastNoticeKey = key
        lastNoticeAt = now
        onNotice?(PlexError.sanitizeUserMessage(userMessage))
    }

    // MARK: Speed, Quality, Markers, Up Next, Tracks

    public func setPlaybackSpeed(_ speed: Double) {
        guard !isRoomActive else { return }
        playbackSpeed = speed
        controller.setRate(speed)
    }

    /// Switches playback quality (Original / 1080p / 720p / 480p) and reloads at the current position.
    public func setQuality(_ next: PlaybackQuality) {
        guard next != quality else { return }
        quality = next
        guard let item = current, case .video = presentation, item.playable != .live else { return }
        let resumeMs = controller.state.positionMs
        let wasPlaying = controller.state.status == .playing || controller.state.status == .loading
        start(item, presentation: presentation, resumeAtMs: resumeMs, autoplay: wasPlaying)
    }

    /// Retries loading the active item at the current position (e.g. after switching quality).
    public func retryCurrent() {
        guard let item = current else { return }
        let resumeMs = controller.state.positionMs
        start(item, presentation: presentation, resumeAtMs: resumeMs, autoplay: true)
    }

    public func skipActiveMarker() {
        guard let marker = activeMarker else { return }
        if marker.kind == .credits, marker.isFinal, upNextEpisode != nil, !isRoomActive {
            playUpNext()
            return
        }
        if let onSeek {
            onSeek(marker.endTimeOffset)
        } else {
            controller.seek(toMs: marker.endTimeOffset)
            let state: TimelineState = controller.state.status == .playing ? .playing : .paused
            reportTimelineNow(state: state)
        }
    }

    public func dismissUpNext() {
        upNextDismissed = true
        cancelUpNextCountdown()
    }

    public func playUpNext() {
        guard let next = upNextEpisode else { return }
        // Snapshot the outgoing item synchronously BEFORE mutating `current` or loading `next`
        // so the stopped timeline report never overwrites with position 0 or the next episode's key.
        let outgoing = snapshotCurrentTimeline()
        let nextQueue = upNextEpisodeQueue.isEmpty ? episodeQueue : upNextEpisodeQueue
        cancelUpNextCountdown()
        if let outgoing {
            flushStopped(outgoing)
        }
        upNextDismissed = false
        isBurningSubtitles = false
        sidecarSubtitles = nil
        queue = nil
        episodeQueue = nextQueue
        let following = Self.nextEpisode(after: next, in: nextQueue)
        upNextEpisode = following
        upNextEpisodeQueue = following != nil ? nextQueue : []
        start(next, presentation: .video(next))
        isFullScreen = true
    }

    private func startUpNextPostEndCountdown() {
        cancelUpNextCountdown()
        guard !isRoomActive, !upNextDismissed, upNextEpisode != nil else { return }
        upNextPostEndRemaining = Self.upNextPostEndCountdownSeconds
        upNextCountdownTask = Task { [weak self] in
            while !Task.isCancelled {
                do {
                    try await Task.sleep(for: .seconds(1))
                } catch {
                    return
                }
                guard !Task.isCancelled, let self else { return }
                guard !self.isRoomActive, !self.upNextDismissed, self.upNextEpisode != nil else {
                    self.upNextPostEndRemaining = nil
                    return
                }
                let remaining = (self.upNextPostEndRemaining ?? 1) - 1
                if remaining <= 0 {
                    self.upNextPostEndRemaining = nil
                    self.playUpNext()
                    return
                }
                self.upNextPostEndRemaining = remaining
            }
        }
    }

    private func cancelUpNextCountdown() {
        upNextCountdownTask?.cancel()
        upNextCountdownTask = nil
        upNextPostEndRemaining = nil
    }

    /// Selects an AVFoundation audio track immediately.
    public func selectAVAudioTrack(id: String) {
        controller.selectAudioTrack(id: id)
    }

    /// Selects an AVFoundation subtitle track (`nil` turns subtitles off).
    public func selectAVSubtitleTrack(id: String?) {
        sidecarSubtitles = nil
        controller.selectSubtitleTrack(id: id)
    }

    /// Persists a Plex audio stream selection on the server and switches tracks cleanly.
    public func selectPlexAudioStream(_ streamID: Int) {
        guard let server, let item = current, let partID = item.firstPart?.part.id else { return }
        selectedPlexAudioID = streamID
        let resumeMs = controller.state.positionMs
        let wasPlaying = controller.state.status == .playing
        let context = self.context
        let matchedAVTrack = matchAVTrack(for: item.audioStreams.first(where: { $0.id == streamID }), in: controller.state.audioTracks)
        if let matchedAVTrack {
            controller.selectAudioTrack(id: matchedAVTrack.id)
        }
        Task { [weak self] in
            do throws(PlexError) {
                try await PlexLibrary.selectStreams(context, server, partID: partID, audioStreamID: streamID)
            } catch {
                self?.reportNonFatal(
                    error,
                    key: "streams-audio-\(partID)",
                    userMessage: "Could not save audio track selection on \(server.name)."
                )
            }
            guard let self, self.current?.ratingKey == item.ratingKey else { return }
            if matchedAVTrack == nil {
                self.start(item, presentation: self.presentation, resumeAtMs: resumeMs, autoplay: wasPlaying)
            }
        }
    }

    /// Persists a Plex subtitle stream selection (`nil` = Off, sent as `0`):
    /// - External text subtitles (`stream.key`) load client-side WebVTT/SRT cues with zero reload.
    /// - Bitmap/image subtitles (PGS/VobSub) request server burn-in (`subtitles=burn`).
    /// - Embedded text subtitles use native `AVMediaSelectionGroup` when available.
    public func selectPlexSubtitleStream(_ streamID: Int?) {
        guard let server, let item = current, let partID = item.firstPart?.part.id else { return }
        selectedPlexSubtitleID = streamID
        let resumeMs = controller.state.positionMs
        let wasPlaying = controller.state.status == .playing
        let context = self.context
        let wasBurning = isBurningSubtitles

        guard let streamID, let stream = item.subtitleStreams.first(where: { $0.id == streamID }) else {
            subtitleTask?.cancel()
            sidecarSubtitles = nil
            isBurningSubtitles = false
            controller.selectSubtitleTrack(id: nil)
            Task { [weak self] in
                do throws(PlexError) {
                    try await PlexLibrary.selectStreams(context, server, partID: partID, subtitleStreamID: 0)
                } catch {
                    self?.reportNonFatal(
                        error,
                        key: "streams-sub-\(partID)",
                        userMessage: "Could not update subtitle selection on \(server.name)."
                    )
                }
                guard let self, self.current?.ratingKey == item.ratingKey else { return }
                if wasBurning {
                    self.start(item, presentation: self.presentation, resumeAtMs: resumeMs, autoplay: wasPlaying)
                }
            }
            return
        }

        if stream.isSidecarTextSubtitle, let streamKey = stream.key {
            isBurningSubtitles = false
            controller.selectSubtitleTrack(id: nil)
            loadSidecarSubtitle(streamID: stream.id, key: streamKey, server: server)
            Task { [weak self] in
                do throws(PlexError) {
                    try await PlexLibrary.selectStreams(context, server, partID: partID, subtitleStreamID: streamID)
                } catch {
                    self?.reportNonFatal(
                        error,
                        key: "streams-sub-\(partID)",
                        userMessage: "Could not save subtitle selection on \(server.name)."
                    )
                }
                guard let self, self.current?.ratingKey == item.ratingKey else { return }
                if wasBurning {
                    self.start(item, presentation: self.presentation, resumeAtMs: resumeMs, autoplay: wasPlaying)
                }
            }
            return
        }

        subtitleTask?.cancel()
        sidecarSubtitles = nil

        if stream.isImageSubtitle {
            isBurningSubtitles = true
            controller.selectSubtitleTrack(id: nil)
            Task { [weak self] in
                do throws(PlexError) {
                    try await PlexLibrary.selectStreams(context, server, partID: partID, subtitleStreamID: streamID)
                } catch {
                    self?.reportNonFatal(
                        error,
                        key: "streams-sub-\(partID)",
                        userMessage: "Could not save subtitle selection on \(server.name)."
                    )
                }
                guard let self, self.current?.ratingKey == item.ratingKey else { return }
                self.start(item, presentation: self.presentation, resumeAtMs: resumeMs, autoplay: wasPlaying)
            }
            return
        }

        // Embedded text subtitle: switch natively when present in AVMediaSelectionGroup.
        isBurningSubtitles = false
        let matchedAV = matchAVTrack(for: stream, in: controller.state.subtitleTracks)
        if let matchedAV {
            controller.selectSubtitleTrack(id: matchedAV.id)
        }
        Task { [weak self] in
            do throws(PlexError) {
                try await PlexLibrary.selectStreams(context, server, partID: partID, subtitleStreamID: streamID)
            } catch {
                self?.reportNonFatal(
                    error,
                    key: "streams-sub-\(partID)",
                    userMessage: "Could not save subtitle selection on \(server.name)."
                )
            }
            guard let self, self.current?.ratingKey == item.ratingKey else { return }
            if matchedAV == nil || wasBurning {
                self.start(item, presentation: self.presentation, resumeAtMs: resumeMs, autoplay: wasPlaying)
            }
        }
    }

    private func loadSidecarSubtitle(streamID: Int, key: String, server: VerifiedServer) {
        subtitleTask?.cancel()
        let context = self.context
        let ratingKey = current?.ratingKey
        subtitleTask = Task { [weak self] in
            do throws(PlexError) {
                let raw = try await PlexLibrary.subtitleText(context, server, streamKey: key)
                let cues = SubtitleParser.parse(raw)
                guard !Task.isCancelled, let self, self.current?.ratingKey == ratingKey else { return }
                self.sidecarSubtitles = SubtitleTrack(streamID: streamID, cues: cues)
            } catch {
                guard !Task.isCancelled, let self else { return }
                self.reportNonFatal(
                    error,
                    key: "subtitle-fetch-\(streamID)",
                    userMessage: "Could not load external subtitles from \(server.name)."
                )
            }
        }
    }

    private func matchAVTrack(for stream: MediaStream?, in tracks: [MediaTrackOption]) -> MediaTrackOption? {
        guard let stream, !tracks.isEmpty else { return nil }
        if let exact = tracks.first(where: { $0.displayName.localizedCaseInsensitiveCompare(stream.label) == .orderedSame }) {
            return exact
        }
        if let code = stream.languageCode?.lowercased(), !code.isEmpty {
            if let langMatch = tracks.first(where: { $0.languageCode?.lowercased().hasPrefix(code.prefix(2)) == true }) {
                return langMatch
            }
        }
        if let language = stream.language, !language.isEmpty {
            return tracks.first { $0.displayName.localizedCaseInsensitiveContains(language) }
        }
        return nil
    }

    func clearError() { error = nil }

    public func next() {
        let outgoing = snapshotCurrentTimeline()
        guard var queue, queue.advance() else { return stop() }
        if let outgoing { flushStopped(outgoing) }
        self.queue = queue
        start(queue.current, presentation: .music(queue.current))
    }

    public func previous() {
        let outgoing = snapshotCurrentTimeline()
        guard var queue else { return }
        if let outgoing { flushStopped(outgoing) }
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
        if let outgoing = snapshotCurrentTimeline() {
            flushStopped(outgoing)
        }
        timelineTask?.cancel()
        timelineTask = nil
        enrichTask?.cancel()
        enrichTask = nil
        subtitleTask?.cancel()
        subtitleTask = nil
        cancelUpNextCountdown()
        controller.stop()
        nowPlaying.detach()
        presentation = .none
        queue = nil
        episodeQueue = []
        upNextEpisodeQueue = []
        upNextEpisode = nil
        upNextDismissed = false
        playbackSpeed = 1.0
        selectedPlexAudioID = nil
        selectedPlexSubtitleID = nil
        sidecarSubtitles = nil
        isBurningSubtitles = false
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
            if let server, durationMs > 0 {
                let snapshot = TimelineSnapshot(
                    item: item,
                    positionMs: durationMs,
                    durationMs: durationMs,
                    alreadyScrobbled: didAutoScrobble
                )
                didAutoScrobble = true
                flushStopped(snapshot)
            }
            if upNextEpisode != nil, !upNextDismissed, !isRoomActive {
                startUpNextPostEndCountdown()
            }
        }
    }
}
#endif
