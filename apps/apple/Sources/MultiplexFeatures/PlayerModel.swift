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
    let downloadKey: DownloadKey?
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
    @ObservationIgnored private var activeTranscodeSession: (id: String, server: VerifiedServer)?
    @ObservationIgnored private var activeDownloadKey: DownloadKey?
    @ObservationIgnored private var loadedQuality: PlaybackQuality = .original
    @ObservationIgnored private var forceHLSAudioRemux = false
    @ObservationIgnored private var subtitleDeliveryMode: SubtitleDeliveryMode?
    @ObservationIgnored private var subtitleFallback = DirectPlaySubtitleFallback()
    @ObservationIgnored private var pendingQuality: (quality: PlaybackQuality, token: UInt64, generation: UInt64)?
    @ObservationIgnored private var nextPendingQualityToken: UInt64 = 0
    @ObservationIgnored private let trackSwitchCoordinator = TrackSwitchCoordinator()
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
        controller.onTracksLoaded = { [weak self] in self?.handleTracksLoaded() }
    }

    public var current: MediaItem? {
        switch presentation {
        case .none: nil
        case let .video(item), let .music(item): item
        }
    }

    /// Resolves the PMS eligible to receive playback reporting, metadata enrichment,
    /// stream selection, and transcode requests for the current item. Returns `nil` when
    /// playing offline or when an active download belongs to a different server.
    private var targetServerForPlayback: VerifiedServer? {
        DownloadKey.targetServer(activeServer: server, downloadKey: activeDownloadKey)
    }

    private func targetServer(for downloadKey: DownloadKey?) -> VerifiedServer? {
        DownloadKey.targetServer(activeServer: server, downloadKey: downloadKey)
    }

    /// True when the active PMS matches the currently playing item (false offline or for cross-server downloads).
    public var hasMatchingPlaybackServer: Bool {
        targetServerForPlayback != nil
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
        resetTrackSwitchState()
        activeDownloadKey = nil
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
        resetTrackSwitchState()
        activeDownloadKey = nil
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

    /// Plays a downloaded item directly using its exact `(profileUUID, serverMachineIdentifier, ratingKey)` key,
    /// resuming from any locally persisted offline progress and working with zero network connectivity.
    public func playDownloaded(_ entry: DownloadEntry) {
        let item = entry.item
        if let previous = snapshotCurrentTimeline(),
           previous.item.ratingKey != item.ratingKey || previous.downloadKey != entry.key {
            flushStopped(previous)
        }
        cancelUpNextCountdown()
        upNextDismissed = false
        resetTrackSwitchState()
        sidecarSubtitles = nil
        episodeQueue = []
        upNextEpisodeQueue = []
        upNextEpisode = nil

        let offline = downloads?.offlineProgress(for: entry.key)
        let resumeMs = offline?.positionMs ?? UInt64(max(0, item.viewOffset ?? 0))
        let alreadyScrobbled = offline?.scrobbled ?? false

        if item.playable == .audio {
            queue = MusicQueue(tracks: [item], startAt: 0)
            start(
                item,
                presentation: .music(item),
                resumeAtMs: resumeMs,
                autoplay: true,
                preserveScrobble: false,
                initialScrobbled: alreadyScrobbled,
                downloadKey: entry.key
            )
            nowPlaying.attach(to: controller, onNext: { [weak self] in self?.next() }, onPrevious: { [weak self] in self?.previous() })
        } else {
            queue = nil
            start(
                item,
                presentation: .video(item),
                resumeAtMs: resumeMs,
                autoplay: true,
                preserveScrobble: false,
                initialScrobbled: alreadyScrobbled,
                downloadKey: entry.key
            )
            isFullScreen = true
        }
    }

    private func start(_ item: MediaItem, presentation: Presentation) {
        let scopedKey = currentScopedDownloadKey(for: item.ratingKey)
        let offline = scopedKey.flatMap { downloads?.offlineProgress(for: $0) }
        let resumeMs = offline?.positionMs ?? UInt64(max(0, item.viewOffset ?? 0))
        start(
            item,
            presentation: presentation,
            resumeAtMs: resumeMs,
            autoplay: true,
            preserveScrobble: false,
            initialScrobbled: offline?.scrobbled ?? false,
            downloadKey: scopedKey
        )
    }

    private func start(
        _ item: MediaItem,
        presentation: Presentation,
        resumeAtMs: UInt64,
        autoplay: Bool,
        preserveScrobble: Bool = false,
        initialScrobbled: Bool = false,
        downloadKey: DownloadKey? = nil,
        preserveTrackSelection: Bool = false
    ) {
        stopActiveTranscodeSession()
        timelineTask?.cancel()
        enrichTask?.cancel()
        subtitleTask?.cancel()
        let isSameItem = current?.ratingKey == item.ratingKey
            && (downloadKey == nil || activeDownloadKey == nil || activeDownloadKey == downloadKey)
        if !(preserveScrobble && isSameItem) {
            didAutoScrobble = initialScrobbled
        }

        let resolvedDownloadKey = downloadKey
            ?? (isSameItem ? activeDownloadKey : nil)
            ?? currentScopedDownloadKey(for: item.ratingKey)
        activeDownloadKey = resolvedDownloadKey
        let targetServer = targetServer(for: resolvedDownloadKey)

        // Offline downloaded file takes priority when no server transcode/burn-in is required,
        // and always works without network connectivity or when playing a download from another server.
        let allowLocalFile = (targetServer == nil)
            || (!isBurningSubtitles && subtitleDeliveryMode == nil && !forceHLSAudioRemux && !quality.forceTranscode)
        if allowLocalFile,
           let key = resolvedDownloadKey,
           let localURL = downloads?.localFileURL(for: key) {
            let mediaKind: PlaybackMedia = item.playable == .audio ? .audio : .video
            let intent = PlaybackIntent.direct(url: localURL, media: mediaKind, container: localURL.pathExtension.lowercased())
            loadedQuality = .original
            error = nil
            self.presentation = presentation
            if !preserveTrackSelection {
                subtitleFallback.reset()
                pendingQuality = nil
                syncSelectedPlexStreams(from: item)
                trackSwitchCoordinator.reset(to: currentTrackSwitchState)
            }
            subtitleFallback.beginLoad()
            controller.load(intent, resumeAtMs: resumeAtMs, autoplay: autoplay)
            if !isRoomActive && playbackSpeed != 1.0 {
                controller.setRate(playbackSpeed)
            }
            beginTimelineReporting(for: item)
            enrichPlaybackItem(item)
            return
        }

        guard let targetServer else {
            self.presentation = presentation
            error = .playbackUnsupported(
                ratingKey: item.ratingKey,
                title: item.title,
                reason: "it is not downloaded for offline playback on this profile"
            )
            return
        }
        let selectedSubtitle: MediaStream? = if preserveTrackSelection {
            selectedPlexSubtitleID.flatMap { id in item.subtitleStreams.first(where: { $0.id == id }) }
        } else {
            item.subtitleStreams.first(where: \.selected)
        }
        do throws(PlexError) {
            let intent = try PlaybackPlanner.plan(
                identity: identity,
                server: targetServer,
                item: item,
                decoder: controller.backend.decoder,
                offsetSeconds: Double(resumeAtMs) / 1000,
                viewport: (
                    width: MultiplexTokens.capabilities(for: tier).logicalWidth,
                    height: MultiplexTokens.capabilities(for: tier).logicalHeight
                ),
                quality: quality,
                burnSubtitles: isBurningSubtitles,
                subtitleMode: subtitleDeliveryMode,
                selectedSubtitle: selectedSubtitle,
                forceHLSAudioRemux: forceHLSAudioRemux
            )
            if let sessionID = intent.transcodeSessionID {
                activeTranscodeSession = (id: sessionID, server: targetServer)
            }
            loadedQuality = quality
            error = nil
            self.presentation = presentation
            if !preserveTrackSelection {
                subtitleFallback.reset()
                pendingQuality = nil
                syncSelectedPlexStreams(from: item)
                if item.playable == .video {
                    let mode = subtitleFallback.effectiveSubtitleMode(
                        for: selectedSubtitle,
                        quality: quality,
                        forceHLSAudioRemux: forceHLSAudioRemux,
                        forceTranscode: intent.transcodeSessionID != nil && !quality.forceTranscode && !forceHLSAudioRemux,
                        nativeTrackMatchedOverride: true
                    )
                    subtitleDeliveryMode = mode
                    isBurningSubtitles = (mode == .burn)
                }
                trackSwitchCoordinator.reset(to: currentTrackSwitchState)
            } else if item.playable == .video, intent.transcodeSessionID != nil, selectedSubtitle != nil {
                // Keep delivery flags aligned when an incompatible container (e.g. MKV) forces transcode
                // even on `.original` quality and upgrades an active embedded subtitle to `.burn`.
                let nativeMatched = selectedSubtitle.map { subtitleFallback.isNativeTrackMatched(for: $0.id) } ?? true
                let mode = subtitleFallback.effectiveSubtitleMode(
                    for: selectedSubtitle,
                    quality: quality,
                    forceHLSAudioRemux: forceHLSAudioRemux,
                    forceTranscode: true,
                    nativeTrackMatchedOverride: nativeMatched && !isBurningSubtitles
                )
                if subtitleDeliveryMode != mode || isBurningSubtitles != (mode == .burn) {
                    subtitleDeliveryMode = mode
                    isBurningSubtitles = (mode == .burn)
                    trackSwitchCoordinator.syncSubtitleDelivery(isBurning: isBurningSubtitles, mode: subtitleDeliveryMode)
                }
            }
            subtitleFallback.beginLoad()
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

    private func currentScopedDownloadKey(for ratingKey: String) -> DownloadKey? {
        guard let profileUUID = downloads?.activeProfileUUID,
              let serverID = server?.machineIdentifier ?? downloads?.activeServerMachineIdentifier,
              !profileUUID.isEmpty,
              !serverID.isEmpty
        else { return nil }
        return DownloadKey(
            profileUUID: profileUUID,
            serverMachineIdentifier: serverID,
            ratingKey: ratingKey
        )
    }

    private func stopActiveTranscodeSession() {
        guard let active = activeTranscodeSession else { return }
        activeTranscodeSession = nil
        let context = self.context
        Task {
            do throws(PlexError) {
                try await LibraryClient.stopTranscode(context, server: active.server, session: active.id)
            } catch {
                Self.log.error("Failed to stop transcode session \(active.id, privacy: .public): \(error.description, privacy: .public)")
            }
        }
    }

    private func syncSelectedPlexStreams(from item: MediaItem) {
        selectedPlexAudioID = item.audioStreams.first(where: \.selected)?.id ?? item.audioStreams.first?.id
        selectedPlexSubtitleID = item.subtitleStreams.first(where: \.selected)?.id
    }

    private func enrichPlaybackItem(_ item: MediaItem) {
        guard let server = targetServerForPlayback, item.playable == .video else { return }
        let context = self.context
        let ratingKey = item.ratingKey
        let existingQueue = episodeQueue
        let enrichGeneration = trackSwitchCoordinator.generation
        enrichTask = Task { [weak self] in
            let enriched: MediaItem
            do throws(PlexError) {
                enriched = try await PlexLibrary.metadata(context, server, ratingKey: ratingKey, includeMarkers: true)
            } catch {
                guard !Task.isCancelled, let self else { return }
                Self.log.error("Metadata enrichment failed for \(ratingKey, privacy: .public): \(error.description, privacy: .public)")
                return
            }

            guard !Task.isCancelled,
                  let self,
                  self.current?.ratingKey == ratingKey,
                  self.targetServerForPlayback?.machineIdentifier == server.machineIdentifier else { return }
            if case .video = self.presentation {
                self.presentation = .video(enriched)
                if self.trackSwitchCoordinator.generation == enrichGeneration {
                    self.syncSelectedPlexStreams(from: enriched)
                    self.trackSwitchCoordinator.syncCommitted(
                        audioID: self.selectedPlexAudioID,
                        subtitleID: self.selectedPlexSubtitleID
                    )
                    if let subID = self.selectedPlexSubtitleID,
                       let stream = enriched.subtitleStreams.first(where: { $0.id == subID }),
                       stream.isSidecarTextSubtitle,
                       let key = stream.key,
                       self.sidecarSubtitles?.streamID != subID {
                        self.loadSidecarSubtitle(streamID: subID, key: key, server: server)
                    }
                    self.applyNativeTracksAfterLoad()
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

            guard !Task.isCancelled,
                  self.current?.ratingKey == ratingKey,
                  self.targetServerForPlayback?.machineIdentifier == server.machineIdentifier else { return }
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
            alreadyScrobbled: didAutoScrobble,
            downloadKey: activeDownloadKey ?? currentScopedDownloadKey(for: item.ratingKey)
        )
    }

    private func flushStopped(_ snapshot: TimelineSnapshot) {
        let progress = Double(snapshot.positionMs) / Double(snapshot.durationMs)
        let reachedScrobble = snapshot.alreadyScrobbled || progress >= Self.autoScrobbleThreshold

        guard let targetServer = targetServer(for: snapshot.downloadKey) else {
            if let key = snapshot.downloadKey {
                downloads?.recordOfflineProgress(
                    key: key,
                    title: snapshot.item.title,
                    positionMs: snapshot.positionMs,
                    durationMs: snapshot.durationMs,
                    scrobbled: reachedScrobble
                )
            }
            return
        }
        let context = self.context
        let onCommit = onProgressCommitted
        Task { [weak self] in
            var syncFailed = false
            do throws(PlexError) {
                try await PlexLibrary.timeline(
                    context,
                    targetServer,
                    ratingKey: snapshot.item.ratingKey,
                    state: .stopped,
                    timeMs: snapshot.positionMs,
                    durationMs: snapshot.durationMs
                )
            } catch {
                syncFailed = true
                self?.reportNonFatal(
                    error,
                    key: "timeline-\(snapshot.item.ratingKey)",
                    userMessage: "Could not save playback progress for \"\(snapshot.item.title)\" on \(targetServer.name)."
                )
            }
            if !snapshot.alreadyScrobbled, progress >= Self.autoScrobbleThreshold {
                do throws(PlexError) {
                    try await PlexLibrary.scrobble(context, targetServer, ratingKey: snapshot.item.ratingKey)
                } catch {
                    syncFailed = true
                    self?.reportNonFatal(
                        error,
                        key: "scrobble-\(snapshot.item.ratingKey)",
                        userMessage: "Could not mark \"\(snapshot.item.title)\" as watched on \(targetServer.name)."
                    )
                }
            }
            if syncFailed, let key = snapshot.downloadKey {
                self?.downloads?.recordOfflineProgress(
                    key: key,
                    title: snapshot.item.title,
                    positionMs: snapshot.positionMs,
                    durationMs: snapshot.durationMs,
                    scrobbled: reachedScrobble
                )
            } else if !syncFailed, let key = snapshot.downloadKey {
                self?.downloads?.clearOfflineProgress(for: key)
            }
            onCommit?()
        }
    }

    private func sendTimeline(state: TimelineState, snapshot: TimelineSnapshot) async {
        let progress = Double(snapshot.positionMs) / Double(snapshot.durationMs)
        guard let targetServer = targetServer(for: snapshot.downloadKey) else {
            if progress >= Self.autoScrobbleThreshold, current?.ratingKey == snapshot.item.ratingKey {
                didAutoScrobble = true
            }
            if let key = snapshot.downloadKey {
                downloads?.recordOfflineProgress(
                    key: key,
                    title: snapshot.item.title,
                    positionMs: snapshot.positionMs,
                    durationMs: snapshot.durationMs,
                    scrobbled: didAutoScrobble || progress >= Self.autoScrobbleThreshold
                )
            }
            return
        }
        do throws(PlexError) {
            try await PlexLibrary.timeline(
                context,
                targetServer,
                ratingKey: snapshot.item.ratingKey,
                state: state,
                timeMs: snapshot.positionMs,
                durationMs: snapshot.durationMs
            )
        } catch {
            if let key = snapshot.downloadKey {
                downloads?.recordOfflineProgress(
                    key: key,
                    title: snapshot.item.title,
                    positionMs: snapshot.positionMs,
                    durationMs: snapshot.durationMs,
                    scrobbled: didAutoScrobble || progress >= Self.autoScrobbleThreshold
                )
            }
            reportNonFatal(
                error,
                key: "timeline-\(snapshot.item.ratingKey)",
                userMessage: "Could not sync playback progress with \(targetServer.name). Playback continues normally."
            )
            return
        }

        if progress >= Self.autoScrobbleThreshold, !didAutoScrobble, current?.ratingKey == snapshot.item.ratingKey {
            do throws(PlexError) {
                try await PlexLibrary.scrobble(context, targetServer, ratingKey: snapshot.item.ratingKey)
                didAutoScrobble = true
                if let key = snapshot.downloadKey {
                    downloads?.clearOfflineProgress(for: key)
                }
                onProgressCommitted?()
            } catch {
                if let key = snapshot.downloadKey {
                    downloads?.recordOfflineProgress(
                        key: key,
                        title: snapshot.item.title,
                        positionMs: snapshot.positionMs,
                        durationMs: snapshot.durationMs,
                        scrobbled: true
                    )
                }
                reportNonFatal(
                    error,
                    key: "scrobble-\(snapshot.item.ratingKey)",
                    userMessage: "Could not mark \"\(snapshot.item.title)\" as watched on \(targetServer.name)."
                )
            }
        } else if state == .stopped {
            if let key = snapshot.downloadKey {
                downloads?.clearOfflineProgress(for: key)
            }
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

    private var effectivePendingQuality: PlaybackQuality? {
        guard let pending = pendingQuality,
              pending.generation == trackSwitchCoordinator.generation
        else { return nil }
        return pending.quality
    }

    /// Switches playback quality (Original / 1080p / 720p / 480p) and reloads at the current position,
    /// serialized strictly behind any in-flight `PUT /library/parts/{id}` stream switch.
    /// Preserves existing playback and `quality` if PMS stream reconciliation fails.
    public func setQuality(_ next: PlaybackQuality) {
        guard next != (effectivePendingQuality ?? quality) else { return }
        guard let targetServer = targetServerForPlayback,
              let item = current,
              case .video = presentation,
              item.playable != .live
        else {
            pendingQuality = nil
            quality = next
            return
        }

        let ratingKey = item.ratingKey
        let serverID = targetServer.machineIdentifier
        let targetQuality = next
        let reconcile = makeReconcilePersist(for: item, server: targetServer)
        nextPendingQualityToken &+= 1
        let token = nextPendingQualityToken

        trackSwitchCoordinator.enqueueBarrier(
            transformState: { [weak self] committed in
                guard let self else { return committed }
                let activeItem = self.current ?? item
                return self.reconciledTrackState(committed, for: activeItem, quality: targetQuality)
            },
            isContextValid: { [weak self] in
                guard let self else { return false }
                return self.current?.ratingKey == ratingKey
                    && self.targetServerForPlayback?.machineIdentifier == serverID
                    && self.pendingQuality?.token == token
            },
            reconcilePersist: reconcile,
            readLiveSnapshot: { [weak self] in
                self?.livePlaybackSnapshot() ?? LivePlaybackSnapshot(positionMs: 0, autoplay: false)
            },
            onComplete: { [weak self] outcome in
                guard let self else { return }
                if self.pendingQuality?.token == token {
                    self.pendingQuality = nil
                }
                switch outcome {
                case let .executed(state, snapshot):
                    self.quality = targetQuality
                    self.applyTrackSwitchState(state)
                    let activeItem = self.current ?? item
                    if state.isBurningSubtitles {
                        self.subtitleTask?.cancel()
                        self.sidecarSubtitles = nil
                        self.controller.selectSubtitleTrack(id: nil)
                    }
                    self.start(
                        activeItem,
                        presentation: self.presentation,
                        resumeAtMs: snapshot.positionMs,
                        autoplay: snapshot.autoplay,
                        preserveScrobble: true,
                        preserveTrackSelection: true
                    )
                case let .reconciliationFailed(error):
                    self.reportNonFatal(
                        error,
                        key: "streams-reconcile-quality-\(ratingKey)-\(self.trackSwitchCoordinator.generation)",
                        userMessage: "Could not sync track selection with \(targetServer.name). Quality stayed at \(self.quality.shortLabel); try again."
                    )
                case .superseded:
                    break
                }
            }
        )
        pendingQuality = (quality: targetQuality, token: token, generation: trackSwitchCoordinator.generation)
    }

    /// Retries loading the active item at the current position (e.g. after switching quality),
    /// serialized strictly behind any in-flight `PUT /library/parts/{id}` stream switch.
    public func retryCurrent() {
        guard let item = current else { return }
        let ratingKey = item.ratingKey
        let downloadKey = activeDownloadKey
        let targetServer = targetServerForPlayback
        let reconcile = targetServer.flatMap { makeReconcilePersist(for: item, server: $0) }

        trackSwitchCoordinator.enqueueBarrier(
            transformState: { [weak self] committed in
                guard let self, self.targetServerForPlayback != nil else { return committed }
                let activeItem = self.current ?? item
                return self.reconciledTrackState(committed, for: activeItem, quality: self.quality)
            },
            isContextValid: { [weak self] in
                guard let self else { return false }
                return self.current?.ratingKey == ratingKey && self.activeDownloadKey == downloadKey
            },
            reconcilePersist: reconcile,
            readLiveSnapshot: { [weak self] in
                LivePlaybackSnapshot(positionMs: self?.controller.state.positionMs ?? 0, autoplay: true)
            },
            onComplete: { [weak self] outcome in
                guard let self else { return }
                switch outcome {
                case let .executed(state, snapshot):
                    self.applyTrackSwitchState(state)
                    let activeItem = self.current ?? item
                    if state.isBurningSubtitles {
                        self.subtitleTask?.cancel()
                        self.sidecarSubtitles = nil
                        self.controller.selectSubtitleTrack(id: nil)
                    }
                    self.start(
                        activeItem,
                        presentation: self.presentation,
                        resumeAtMs: snapshot.positionMs,
                        autoplay: snapshot.autoplay,
                        preserveScrobble: true,
                        preserveTrackSelection: true
                    )
                case let .reconciliationFailed(error):
                    let serverLabel = targetServer?.name ?? "Plex Media Server"
                    self.reportNonFatal(
                        error,
                        key: "streams-reconcile-retry-\(ratingKey)-\(self.trackSwitchCoordinator.generation)",
                        userMessage: "Could not sync track selection with \(serverLabel). Existing playback was kept; try again."
                    )
                case .superseded:
                    break
                }
            }
        )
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
        resetTrackSwitchState()
        activeDownloadKey = nil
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
        guard let item = current else { return }
        let stream = item.audioStreams.first(where: { $0.id == streamID })
        let matchedAVTrack = matchAVTrack(for: stream, in: controller.state.audioTracks, plexStreams: item.audioStreams)

        var proposed = trackSwitchCoordinator.activeState
        proposed.selectedAudioID = streamID
        proposed.forceHLSAudioRemux = matchedAVTrack == nil

        guard let targetServer = targetServerForPlayback, let partID = item.firstPart?.part.id else {
            if let matchedAVTrack {
                trackSwitchCoordinator.commitLocal(proposed)
                applyTrackSwitchState(proposed)
                controller.selectAudioTrack(id: matchedAVTrack.id)
            }
            return
        }

        if let subID = proposed.selectedSubtitleID,
           let subtitleStream = item.subtitleStreams.first(where: { $0.id == subID }) {
            let nativeSubMatched = subtitleFallback.isNativeTrackMatched(for: subID)
                && (!proposed.isBurningSubtitles
                    || matchAVTrack(for: subtitleStream, in: controller.state.subtitleTracks, plexStreams: item.subtitleStreams) != nil)
            let mode = subtitleFallback.effectiveSubtitleMode(
                for: subtitleStream,
                quality: quality,
                forceHLSAudioRemux: proposed.forceHLSAudioRemux,
                nativeTrackMatchedOverride: nativeSubMatched
            )
            proposed.subtitleDeliveryMode = mode
            proposed.isBurningSubtitles = (mode == .burn)
        }

        submitTrackSwitch(
            for: item,
            server: targetServer,
            partID: partID,
            selection: proposed.streamSelection,
            proposedState: proposed,
            noticeKeyPrefix: "streams-audio",
            failureMessage: "Could not switch audio track on \(targetServer.name). Current audio keeps playing; try again."
        )
    }

    /// Persists a Plex subtitle stream selection (`nil` = Off, sent as `0`):
    /// - External text subtitles (`stream.key`) load client-side WebVTT/SRT cues with zero reload when not burning.
    /// - Bitmap/image subtitles (PGS/VobSub) force HLS transcode with server burn-in (`subtitles=burn`).
    /// - Embedded text subtitles switch natively in `AVMediaSelectionGroup` when matched, or force
    ///   HLS transcode with `subtitles=burn` and a fresh transcode session UUID.
    public func selectPlexSubtitleStream(_ streamID: Int?) {
        guard let item = current else { return }
        var proposed = trackSwitchCoordinator.activeState

        guard let streamID, let stream = item.subtitleStreams.first(where: { $0.id == streamID }) else {
            proposed.selectedSubtitleID = nil
            proposed.isBurningSubtitles = false
            proposed.subtitleDeliveryMode = nil

            guard let targetServer = targetServerForPlayback, let partID = item.firstPart?.part.id else {
                trackSwitchCoordinator.commitLocal(proposed)
                applyTrackSwitchState(proposed)
                subtitleTask?.cancel()
                sidecarSubtitles = nil
                controller.selectSubtitleTrack(id: nil)
                return
            }

            submitTrackSwitch(
                for: item,
                server: targetServer,
                partID: partID,
                selection: proposed.streamSelection,
                proposedState: proposed,
                noticeKeyPrefix: "streams-sub",
                failureMessage: "Could not turn off subtitles on \(targetServer.name). Current subtitles keep playing; try again."
            )
            return
        }

        if stream.isSidecarTextSubtitle, stream.key != nil {
            guard let targetServer = targetServerForPlayback, let partID = item.firstPart?.part.id else { return }
            proposed.selectedSubtitleID = streamID
            proposed.isBurningSubtitles = false
            proposed.subtitleDeliveryMode = nil

            submitTrackSwitch(
                for: item,
                server: targetServer,
                partID: partID,
                selection: proposed.streamSelection,
                proposedState: proposed,
                noticeKeyPrefix: "streams-sub",
                failureMessage: "Could not switch subtitles on \(targetServer.name). Current subtitles keep playing; try again."
            )
            return
        }

        if stream.isImageSubtitle {
            guard let targetServer = targetServerForPlayback, let partID = item.firstPart?.part.id else { return }
            proposed.selectedSubtitleID = streamID
            proposed.isBurningSubtitles = true
            proposed.subtitleDeliveryMode = .burn

            submitTrackSwitch(
                for: item,
                server: targetServer,
                partID: partID,
                selection: proposed.streamSelection,
                proposedState: proposed,
                noticeKeyPrefix: "streams-sub",
                failureMessage: "Could not switch subtitles on \(targetServer.name). Current subtitles keep playing; try again."
            )
            return
        }

        // Embedded text subtitle: switch natively when Direct Playing and matched in AVMediaSelectionGroup,
        // otherwise force HLS transcode with `subtitles=burn` and a fresh session UUID
        // (live PMS rejects `subtitles=sidecar` on `X-Plex-Platform=iOS` with HTTP 400).
        let matchedAV = matchAVTrack(for: stream, in: controller.state.subtitleTracks, plexStreams: item.subtitleStreams)
        let isDirectPlayOriginal = activeTranscodeSession == nil && quality == .original && !forceHLSAudioRemux
        let nativeTrackMatched = subtitleFallback.observeManualSelection(
            subtitleID: streamID,
            matchedNativeTrack: matchedAV != nil,
            isDirectPlayOriginal: isDirectPlayOriginal,
            isBurningSubtitles: isBurningSubtitles
        )
        guard let targetServer = targetServerForPlayback, let partID = item.firstPart?.part.id else {
            if let matchedAV {
                proposed.selectedSubtitleID = streamID
                proposed.isBurningSubtitles = false
                proposed.subtitleDeliveryMode = nil
                trackSwitchCoordinator.commitLocal(proposed)
                applyTrackSwitchState(proposed)
                subtitleTask?.cancel()
                sidecarSubtitles = nil
                controller.selectSubtitleTrack(id: matchedAV.id)
            }
            return
        }

        let mode = subtitleFallback.effectiveSubtitleMode(
            for: stream,
            quality: quality,
            forceHLSAudioRemux: proposed.forceHLSAudioRemux,
            nativeTrackMatchedOverride: nativeTrackMatched
        )
        proposed.selectedSubtitleID = streamID
        proposed.isBurningSubtitles = (mode == .burn)
        proposed.subtitleDeliveryMode = mode

        submitTrackSwitch(
            for: item,
            server: targetServer,
            partID: partID,
            selection: proposed.streamSelection,
            proposedState: proposed,
            noticeKeyPrefix: "streams-sub",
            failureMessage: "Could not switch subtitles on \(targetServer.name). Current subtitles keep playing; try again."
        )
    }

    private var currentTrackSwitchState: TrackSwitchState {
        TrackSwitchState(
            selectedAudioID: selectedPlexAudioID,
            selectedSubtitleID: selectedPlexSubtitleID,
            isBurningSubtitles: isBurningSubtitles,
            subtitleDeliveryMode: subtitleDeliveryMode,
            forceHLSAudioRemux: forceHLSAudioRemux
        )
    }

    private func applyTrackSwitchState(_ state: TrackSwitchState) {
        selectedPlexAudioID = state.selectedAudioID
        selectedPlexSubtitleID = state.selectedSubtitleID
        isBurningSubtitles = state.isBurningSubtitles
        subtitleDeliveryMode = state.subtitleDeliveryMode
        forceHLSAudioRemux = state.forceHLSAudioRemux
    }

    private func resetTrackSwitchState(_ state: TrackSwitchState = TrackSwitchState()) {
        subtitleFallback.reset()
        pendingQuality = nil
        trackSwitchCoordinator.reset(to: state)
        applyTrackSwitchState(state)
    }

    private func makeReconcilePersist(
        for item: MediaItem,
        server targetServer: VerifiedServer
    ) -> (@Sendable (TrackStreamSelection) async throws(PlexError) -> Void)? {
        guard let partID = item.firstPart?.part.id else { return nil }
        let context = self.context
        let persist: @Sendable (TrackStreamSelection) async throws(PlexError) -> Void = { payload throws(PlexError) in
            try await PlexLibrary.selectStreams(
                context,
                targetServer,
                partID: partID,
                audioStreamID: payload.audioStreamID,
                subtitleStreamID: payload.subtitleStreamID
            )
        }
        return persist
    }

    private func reconciledTrackState(
        _ state: TrackSwitchState,
        for item: MediaItem,
        quality: PlaybackQuality
    ) -> TrackSwitchState {
        subtitleFallback.reconciledTrackState(state, for: item, quality: quality)
    }

    private func handleTracksLoaded() {
        subtitleFallback.markTracksLoaded()
        applyNativeTracksAfterLoad()
    }

    private func applyNativeTracksAfterLoad() {
        guard case let .video(item) = presentation else { return }

        if !forceHLSAudioRemux,
           activeTranscodeSession == nil,
           let audioID = selectedPlexAudioID,
           let stream = item.audioStreams.first(where: { $0.id == audioID }),
           let matchedAV = matchAVTrack(for: stream, in: controller.state.audioTracks, plexStreams: item.audioStreams),
           !matchedAV.isSelected {
            controller.selectAudioTrack(id: matchedAV.id)
        }

        let nativeSubtitleTracks = controller.state.subtitleTracks
        let selectedNativeSubtitleIDs = Set(nativeSubtitleTracks.filter(\.isSelected).map(\.id))
        let action = subtitleFallback.evaluateSubtitleTracks(
            selectedSubtitleID: selectedPlexSubtitleID,
            plexSubtitleStreams: item.subtitleStreams,
            nativeSubtitleTracks: nativeSubtitleTracks.map(\.descriptor),
            selectedNativeSubtitleIDs: selectedNativeSubtitleIDs,
            isBurningSubtitles: isBurningSubtitles,
            subtitleDeliveryMode: subtitleDeliveryMode,
            quality: quality,
            forceHLSAudioRemux: forceHLSAudioRemux,
            hasActiveTranscodeSession: activeTranscodeSession != nil,
            canTriggerBurnFallback: targetServerForPlayback != nil && item.playable != .live
        )

        switch action {
        case .none:
            break
        case .clearNativeSubtitle:
            controller.selectSubtitleTrack(id: nil)
        case let .selectNativeSubtitle(trackID):
            controller.selectSubtitleTrack(id: trackID)
        case let .triggerBurnFallback(subtitleID):
            triggerOneShotBurnFallback(for: item, subtitleID: subtitleID)
        }
    }

    private func triggerOneShotBurnFallback(for item: MediaItem, subtitleID: Int) {
        guard let targetServer = targetServerForPlayback,
              case .video = presentation,
              item.playable != .live
        else { return }

        let ratingKey = item.ratingKey
        let serverID = targetServer.machineIdentifier
        let reconcile = makeReconcilePersist(for: item, server: targetServer)

        trackSwitchCoordinator.enqueueBarrier(
            transformState: { committed in
                DirectPlaySubtitleFallback.applyBurnFallback(to: committed, subtitleID: subtitleID)
            },
            isContextValid: { [weak self] in
                guard let self else { return false }
                return self.current?.ratingKey == ratingKey
                    && self.targetServerForPlayback?.machineIdentifier == serverID
                    && self.trackSwitchCoordinator.committedState.selectedSubtitleID == subtitleID
                    && !self.trackSwitchCoordinator.committedState.isBurningSubtitles
            },
            reconcilePersist: reconcile,
            readLiveSnapshot: { [weak self] in
                self?.livePlaybackSnapshot() ?? LivePlaybackSnapshot(positionMs: 0, autoplay: false)
            },
            onComplete: { [weak self] outcome in
                guard let self else { return }
                switch outcome {
                case let .executed(state, snapshot):
                    self.applyTrackSwitchState(state)
                    let activeItem = self.current ?? item
                    if state.isBurningSubtitles {
                        self.subtitleTask?.cancel()
                        self.sidecarSubtitles = nil
                        self.controller.selectSubtitleTrack(id: nil)
                    }
                    self.start(
                        activeItem,
                        presentation: self.presentation,
                        resumeAtMs: snapshot.positionMs,
                        autoplay: snapshot.autoplay,
                        preserveScrobble: true,
                        preserveTrackSelection: true
                    )
                case let .reconciliationFailed(error):
                    self.reportNonFatal(
                        error,
                        key: "streams-reconcile-burn-\(ratingKey)-\(self.trackSwitchCoordinator.generation)",
                        userMessage: "Could not sync track selection with \(targetServer.name) before enabling burned subtitles. Existing playback was kept; retry track selection or playback."
                    )
                case .superseded:
                    break
                }
            }
        )
    }

    private func livePlaybackSnapshot() -> LivePlaybackSnapshot {
        LivePlaybackSnapshot(
            positionMs: controller.state.positionMs,
            autoplay: controller.state.status == .playing || controller.state.status == .loading
        )
    }

    private func submitTrackSwitch(
        for item: MediaItem,
        server targetServer: VerifiedServer,
        partID: Int,
        selection: TrackStreamSelection,
        proposedState: TrackSwitchState,
        noticeKeyPrefix: String,
        failureMessage: String
    ) {
        let context = self.context
        let ratingKey = item.ratingKey
        let serverID = targetServer.machineIdentifier

        applyTrackSwitchState(proposedState)
        trackSwitchCoordinator.submit(
            selection: selection,
            proposedState: proposedState,
            isTranscoding: { [weak self] in
                self?.activeTranscodeSession != nil
            },
            forceReload: { [weak self] in
                guard let self else { return false }
                return self.quality != self.loadedQuality
            },
            isContextValid: { [weak self] in
                guard let self else { return false }
                return self.current?.ratingKey == ratingKey
                    && self.targetServerForPlayback?.machineIdentifier == serverID
            },
            persist: { payload throws(PlexError) in
                try await PlexLibrary.selectStreams(
                    context,
                    targetServer,
                    partID: partID,
                    audioStreamID: payload.audioStreamID,
                    subtitleStreamID: payload.subtitleStreamID
                )
            },
            readLiveSnapshot: { [weak self] in
                self?.livePlaybackSnapshot() ?? LivePlaybackSnapshot(positionMs: 0, autoplay: false)
            },
            onComplete: { [weak self] outcome in
                guard let self else { return }
                switch outcome {
                case let .committed(state):
                    self.applyTrackSwitchState(state)
                    self.applyCommittedLocalTracks(for: state, item: self.current ?? item, server: targetServer)
                case let .reloadRequired(state, snapshot):
                    self.applyTrackSwitchState(state)
                    self.subtitleTask?.cancel()
                    self.sidecarSubtitles = nil
                    self.controller.selectSubtitleTrack(id: nil)
                    let activeItem = self.current ?? item
                    self.start(
                        activeItem,
                        presentation: self.presentation,
                        resumeAtMs: snapshot.positionMs,
                        autoplay: snapshot.autoplay,
                        preserveScrobble: true,
                        preserveTrackSelection: true
                    )
                    if !state.isBurningSubtitles,
                       let subID = state.selectedSubtitleID,
                       let stream = activeItem.subtitleStreams.first(where: { $0.id == subID }),
                       stream.isSidecarTextSubtitle,
                       let key = stream.key {
                        self.loadSidecarSubtitle(streamID: subID, key: key, server: targetServer)
                    }
                case let .failed(rolledBackTo, error, restoreError):
                    self.applyTrackSwitchState(rolledBackTo)
                    if let restoreError {
                        Self.log.error("streams-restore-\(partID, privacy: .public): \(restoreError.description, privacy: .public)")
                        let primaryError: PlexError = if case .cancelled = error { restoreError } else { error }
                        self.reportNonFatal(
                            primaryError,
                            key: "\(noticeKeyPrefix)-\(partID)-\(self.trackSwitchCoordinator.generation)",
                            userMessage: "\(failureMessage) Server track selection also needs to resync; retry your track selection or reload playback."
                        )
                    } else {
                        self.reportNonFatal(
                            error,
                            key: "\(noticeKeyPrefix)-\(partID)-\(self.trackSwitchCoordinator.generation)",
                            userMessage: failureMessage
                        )
                    }
                case .superseded:
                    break
                }
            }
        )
    }

    private func applyCommittedLocalTracks(for state: TrackSwitchState, item: MediaItem, server: VerifiedServer) {
        if let audioID = state.selectedAudioID {
            let stream = item.audioStreams.first(where: { $0.id == audioID })
            if let matchedAV = matchAVTrack(for: stream, in: controller.state.audioTracks, plexStreams: item.audioStreams),
               !matchedAV.isSelected {
                controller.selectAudioTrack(id: matchedAV.id)
            }
        }
        if let subID = state.selectedSubtitleID,
           let stream = item.subtitleStreams.first(where: { $0.id == subID }) {
            if stream.isSidecarTextSubtitle, let key = stream.key {
                if controller.state.subtitleTracks.contains(where: \.isSelected) {
                    controller.selectSubtitleTrack(id: nil)
                }
                if sidecarSubtitles?.streamID != subID {
                    loadSidecarSubtitle(streamID: subID, key: key, server: server)
                }
            } else if let matchedAV = matchAVTrack(for: stream, in: controller.state.subtitleTracks, plexStreams: item.subtitleStreams) {
                subtitleTask?.cancel()
                sidecarSubtitles = nil
                if !matchedAV.isSelected {
                    controller.selectSubtitleTrack(id: matchedAV.id)
                }
            }
        } else {
            subtitleTask?.cancel()
            sidecarSubtitles = nil
            if controller.state.subtitleTracks.contains(where: \.isSelected) {
                controller.selectSubtitleTrack(id: nil)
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

    private func matchAVTrack(
        for stream: MediaStream?,
        in tracks: [MediaTrackOption],
        plexStreams: [MediaStream]
    ) -> MediaTrackOption? {
        guard let stream, !tracks.isEmpty else { return nil }
        guard let matched = MediaStreamMatcher.match(
            stream: stream,
            in: tracks.map(\.descriptor),
            plexStreams: plexStreams
        ) else { return nil }
        return tracks.first { $0.id == matched.id }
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
        stopActiveTranscodeSession()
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
        resetTrackSwitchState()
        sidecarSubtitles = nil
        activeDownloadKey = nil
        didAutoScrobble = false
        isFullScreen = false
    }

    /// Refreshes lock-screen metadata; called from the mini-player's timeline.
    public func publishNowPlaying() {
        guard case let .music(track) = presentation else { return }
        nowPlaying.update(title: track.title, artist: track.grandparentTitle, state: controller.state)
    }

    private func itemEnded() {
        stopActiveTranscodeSession()
        if case .music = presentation {
            next()
            return
        }
        if let item = current, item.playable != .live {
            let durationMs = effectiveDurationMs(for: item)
            if durationMs > 0 {
                let snapshot = TimelineSnapshot(
                    item: item,
                    positionMs: durationMs,
                    durationMs: durationMs,
                    alreadyScrobbled: didAutoScrobble,
                    downloadKey: activeDownloadKey ?? currentScopedDownloadKey(for: item.ratingKey)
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
