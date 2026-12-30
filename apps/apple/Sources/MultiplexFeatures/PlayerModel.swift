#if os(iOS) || os(tvOS)
import Foundation
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import MultiplexMedia
import Observation
import os
import UIKit

private struct TimelineSnapshot: Sendable {
    let item: MediaItem
    let positionMs: UInt64
    let durationMs: UInt64
    let isWatched: Bool
    let placeMs: UInt64?
    let downloadKey: DownloadKey?

    /// Tells equal rating keys on two servers apart.
    var viewingID: String { downloadKey?.storageID ?? item.ratingKey }

    func report(_ state: TimelineState) -> ProgressReport {
        ProgressReport(
            ratingKey: item.ratingKey, state: state, positionMs: positionMs, durationMs: durationMs,
            isWatched: isWatched, placeMs: placeMs
        )
    }
}

/// What is on screen in the player, and the queue behind it.
@MainActor
@Observable
public final class PlayerModel {
    public enum Presentation: Equatable {
        case none
        /// Video (movies, episodes, Live TV): full screen, or behind the mini player on a phone.
        case video(MediaItem)
        /// Music keeps playing in the background behind the mini-player.
        case music(MediaItem)
    }

    public static let availableSpeeds: [Double] = [0.5, 0.75, 1.0, 1.25, 1.5, 1.75, 2.0]
    static let timelineInterval = Duration.seconds(10)
    /// How often the playhead is looked at between reports.
    static let progressTick = Duration.seconds(1)
    static let upNextLeadMs: UInt64 = 30_000
    static let upNextPostEndCountdownSeconds = 10
    static let noticeCooldown = Duration.seconds(30)
    /// Speed while a press is held on the video.
    static let holdSpeed = 2.0
    private static let autoPlayDefaultsKey = "gg.multiplex.autoPlaysNextEpisode"
    private static let defaultsKey = "gg.multiplex.playbackDefaults"
    private static let chosenTracksKey = "gg.multiplex.chosenTracks"
    /// How many videos keep the tracks chosen for them.
    private static let chosenTracksLimit = 500

    /// What a video starts with on this device.
    var defaults = PlaybackDefaults(saved: UserDefaults.standard.dictionary(forKey: PlayerModel.defaultsKey) as? [String: String] ?? [:]) {
        didSet { UserDefaults.standard.set(defaults.saved, forKey: Self.defaultsKey) }
    }
    @ObservationIgnored private var preparation: Task<Void, Never>?
    /// The tracks playing from the settings, where the server has others selected.
    @ObservationIgnored private var deviceChoice: StreamChoice?

    public private(set) var presentation: Presentation = .none
    /// What plays now and what the viewer lined up after it; `nil` for Live TV and in a room.
    public private(set) var queue: PlayQueue?
    public private(set) var error: PlexError?
    public var isFullScreen = false
    public private(set) var controller: any PlaybackController
    public private(set) var playbackSpeed: Double = 1.0
    public private(set) var quality: PlaybackQuality = .original
    /// The episode after this one, in its season or the next.
    private(set) var followingEpisode: MediaItem?
    public var upNextDismissed = false
    public private(set) var upNextPostEndRemaining: Int?
    /// Whether the next episode starts by itself. Remembered between launches.
    public var autoPlaysNextEpisode: Bool = UserDefaults.standard.object(forKey: PlayerModel.autoPlayDefaultsKey) as? Bool ?? true {
        didSet {
            UserDefaults.standard.set(autoPlaysNextEpisode, forKey: Self.autoPlayDefaultsKey)
            if !startsNextByItself { cancelUpNextCountdown() }
        }
    }
    /// True while a press holds playback at double speed.
    public private(set) var isHoldingFastForward = false
    public private(set) var selectedPlexAudioID: Int?
    public private(set) var selectedPlexSubtitleID: Int?
    public private(set) var sidecarSubtitles: SubtitleTrack?
    public private(set) var isBurningSubtitles = false
    public var isRoomActive = false

    /// Takes the active room along to its next episode, instead of playing that for this viewer alone.
    @ObservationIgnored var goOnInRoom: (@MainActor (MediaItem, GoOn) -> Void)?

    @ObservationIgnored var server: VerifiedServer?
    @ObservationIgnored weak var downloads: DownloadsManager?
    @ObservationIgnored var onProgressCommitted: (@MainActor () -> Void)?
    /// Playback got far enough for Plex to count a view, before any server said so.
    @ObservationIgnored var onWatched: (@MainActor (MediaItem) -> Void)?
    @ObservationIgnored var onNotice: (@MainActor (Problem) -> Void)?
    @ObservationIgnored private let context: PlexContext
    @ObservationIgnored private let identity: ClientIdentity
    @ObservationIgnored private let tier: MultiplexTier
    @ObservationIgnored private let nowPlaying = NowPlayingBridge()
    @ObservationIgnored private(set) var episodeQueue: [MediaItem] = []
    @ObservationIgnored private var upNextEpisodeQueue: [MediaItem] = []
    @ObservationIgnored private var timelineTask: Task<Void, Never>?
    @ObservationIgnored private var enrichTask: Task<Void, Never>?
    @ObservationIgnored private var subtitleTask: Task<Void, Never>?
    @ObservationIgnored private var upNextCountdownTask: Task<Void, Never>?
    @ObservationIgnored private var viewing = Viewing(isAudio: false)
    @ObservationIgnored private let reporter = ViewingReporter()
    /// The newest report under way. Plex makes sense of reports only in order, so each waits for the last.
    @ObservationIgnored private var lastReport: Task<Void, Never>?
    /// Every report under way, by a number of its own.
    @ObservationIgnored private var reports: [Int: Task<Void, Never>] = [:]
    @ObservationIgnored private var reportCount = 0
    /// The report that the last title has stopped, until the server answers it.
    @ObservationIgnored private var farewell: Task<Void, Never>?
    /// A server that does not answer must not keep the next title from starting.
    private static let farewellPatience = Duration.milliseconds(1_500)
    @ObservationIgnored private var activeTranscodeSession: (id: String, server: VerifiedServer)?
    @ObservationIgnored private var activeDownloadKey: DownloadKey?
    @ObservationIgnored private var isPlayingLocalFile = false
    @ObservationIgnored private let trackSession = PlayerTrackSession()
    /// The tuned channel playing, whose tuner Plex holds until it hears it stopped.
    @ObservationIgnored private(set) var tunedSession: TunedSession?
    /// How far into its program the channel is, and how long that program runs; `nil` when unknown.
    @ObservationIgnored var liveTiming: ((Date) -> (timeMs: UInt64, durationMs: UInt64)?)?
    /// Tunes the playing channel again; its old session is gone once its stream is. Returns whether it does.
    @ObservationIgnored var onRetune: (() -> Bool)?
    /// Opens the video again where the Watch Together room is. Returns whether there is a room to go by.
    @ObservationIgnored var onRejoin: (() -> Bool)?
    /// The server that has what plays did not answer.
    @ObservationIgnored var onServerSilent: (() -> Void)?
    /// Why the server of a lost stream is not there.
    private var silence: ReachWhy?
    @ObservationIgnored private var streamRecovery = StreamRecovery()
    /// Asks the server of a lost stream until it is there to open the stream again.
    @ObservationIgnored private var recovery: (task: Task<Void, Never>, loss: StreamLoss)?
    @ObservationIgnored private var lastNoticeKey: String?
    @ObservationIgnored private var lastNoticeAt: ContinuousClock.Instant?
    private static let log = Logger(subsystem: "gg.multiplex", category: "PlayerModel")

    private var subtitleDeliveryMode: SubtitleDeliveryMode? { trackSession.subtitleDeliveryMode }
    private var forceHLSAudioRemux: Bool { trackSession.forceHLSAudioRemux }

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
        controller.onEnded = { [weak self] in self?.itemEnded() ?? true }
        controller.onTracksLoaded = { [weak self] in self?.handleTracksLoaded() }
        controller.onStreamLost = { [weak self] loss in self?.recover(loss) ?? false }
        // The app may be closed from here without another word.
        NotificationCenter.default.addObserver(
            forName: UIApplication.didEnterBackgroundNotification, object: nil, queue: .main
        ) { [weak self] _ in
            MainActor.assumeIsolated {
                // A room's title waiting in its lobby has not started: its resume point stays.
                guard let self, self.controller.state.positionMs > 0 else { return }
                if self.controller.state.isUnderWay, let snapshot = self.snapshotCurrentTimeline() { self.keep(snapshot) }
                self.reportTimelineNow(state: self.controller.state.isUnderWay ? .playing : .paused)
            }
        }
        trackSession.onVisibleStateChanged = { [weak self] visible in
            self?.applyVisibleTrackState(visible)
        }
        trackSession.onNotice = { [weak self] notice in
            guard let self else { return }
            if let restoreError = notice.restoreError, let partID = notice.partID {
                Self.log.error("streams-restore-\(partID, privacy: .public): \(restoreError.description, privacy: .public)")
            }
            self.reportNonFatal(notice.error, key: notice.key, userMessage: notice.userMessage)
        }
    }

    /// Why there is no picture, for the player to show in place of its controls.
    var failure: Problem? {
        if case let .failed(problem) = controller.state.status { return problem }
        if let error { return Problem(error) }
        guard isWaitingForServer else { return nil }
        let what = switch current?.playable {
        case .audio: "the music"
        case .live: "the channel"
        default: "the video"
        }
        let goingOn: PlayerWait.GoingOn = isRoomActive ? .whereTheRoomIs : controller.state.wantsToPlay ? .byItself : .paused
        return Problem(PlayerWait(server: targetServerForPlayback?.name, why: silence, what: what, goingOn: goingOn).words)
    }

    /// Whether what plays stands still because its server does not answer.
    var isWaitingForServer: Bool { controller.state.isAwaitingServer || controller.state.isStarved }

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

    /// What the selected subtitle costs, when it is worth knowing.
    var subtitleLoss: String? {
        guard !isPlayingLocalFile, let item = current else { return nil }
        let decoder = controller.backend.decoder
        let audio = item.audioStreams.first { $0.id == selectedPlexAudioID }
        guard PlaybackPlanner.encodesForSubtitle(
            item, decoder: decoder, quality: quality, isBurning: isBurningSubtitles, selectedAudio: audio, forceHLSAudioRemux: forceHLSAudioRemux
        ) else { return nil }
        let video = item.firstPart?.part.streams?.first { $0.kind == .video }
        return SubtitleLoss.note(video: video, audio: audio, playsHDR: decoder.playsHDR, platform: identity.platform)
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

    /// What the viewer queued behind this video. It plays before the following episode.
    private var queuedVideo: MediaItem? {
        guard case .video = presentation else { return nil }
        return queue?.upNext.first
    }

    /// The video that plays when this one ends.
    public var upNextItem: MediaItem? { queuedVideo ?? followingEpisode }

    /// Auto Play decides about the following episode, not about what the viewer queued.
    private var startsNextByItself: Bool { autoPlaysNextEpisode || queuedVideo != nil }

    /// A video that keeps playing behind the pages, in the mini player. Leaving the player on
    /// Apple TV closes the video, and a room's video waits behind its lobby.
    var isMinimized: Bool {
        #if os(iOS)
        guard case .video = presentation else { return false }
        return !isFullScreen && !isRoomActive
        #else
        return false
        #endif
    }

    /// Whether what plays has a mini player under the pages.
    var hasMiniPlayer: Bool {
        if case .music = presentation { true } else { isMinimized }
    }

    /// Remaining seconds shown in the Up Next countdown badge; `nil` when it will not start by itself.
    public var upNextCountdownSeconds: Int? {
        guard startsNextByItself, shouldShowUpNext else { return nil }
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
        guard !upNextDismissed, upNextItem != nil, case let .video(item) = presentation, item.playable != .live else {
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

    /// Loads a Watch Together room's item paused at `atMs`, where the room is. The room, not
    /// personal resume state or autoplay, decides where playback is; `RoomModel` applies it.
    /// - Parameters:
    ///   - presenting: Whether the player opens now, or stays behind the room's lobby.
    ///   - keepsQuality: Whether it follows by itself on what played, with the quality picked there.
    func prepareForRoom(_ item: MediaItem, atMs: UInt64, presenting: Bool, keepsQuality: Bool = false) {
        if let previous = snapshotCurrentTimeline(), previous.item.ratingKey != item.ratingKey {
            flushStopped(previous)
        }
        cancelUpNextCountdown()
        queue = nil
        episodeQueue = []
        upNextEpisodeQueue = []
        followingEpisode = nil
        upNextDismissed = false
        playbackSpeed = 1.0
        resetTrackSwitchState()
        activeDownloadKey = nil
        sidecarSubtitles = nil
        if !keepsQuality { startAtDefaultQuality(on: server) }
        start(item, presentation: .video(item), resumeAtMs: atMs, autoplay: false)
        isFullScreen = presenting
        updateRemoteControls(for: item)
    }

    /// What plays goes on in a room: at its speed, and with nothing lined up here.
    func continueInRoom() {
        cancelUpNextCountdown()
        queue = nil
        upNextEpisodeQueue = []
        setPlaybackSpeed(1)
        isRoomActive = true
        if let current { updateRemoteControls(for: current) }
    }

    /// Plays a tuned channel. Tuning the one already playing opens the same session again, which stays.
    func play(_ session: TunedSession) {
        if let tunedSession, tunedSession.item.key != session.item.key { release(tunedSession) }
        tunedSession = session
        play(session.item)
    }

    /// Hands the tuner of `session` back.
    func release(_ session: TunedSession) {
        report(session, .stopped)
    }

    private func report(_ session: TunedSession, _ state: TimelineState) {
        let positionMs = controller.state.positionMs
        // Plex takes no report without a duration.
        let timing = liveTiming?(Date()) ?? (positionMs, max(1, positionMs))
        let context = self.context
        Task {
            do throws(PlexError) {
                try await LibraryClient.timeline(context, session: session, state: state, timeMs: timing.timeMs, durationMs: timing.durationMs)
            } catch {
                Self.log.error("Live TV report failed: \(error.description, privacy: .public)")
            }
        }
    }

    /// Plans and starts `item`. Tracks start a queue (`queue` defaults to just this track).
    /// - Parameter fromStart: Whether to leave the place this device or the server keeps alone.
    public func play(_ item: MediaItem, queue tracks: [MediaItem] = [], episodeQueue episodes: [MediaItem] = [], fromStart: Bool = false) {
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
            followingEpisode = nil
            let all = tracks.isEmpty ? [item] : tracks
            queue = PlayQueue(items: all, startAt: all.firstIndex { $0.ratingKey == item.ratingKey } ?? 0)
            start(item, presentation: .music(item))
        } else {
            queue = PlayQueue(items: [item])
            episodeQueue = episodes
            let nextInSeason = Self.nextEpisode(after: item, in: episodes)
            followingEpisode = nextInSeason
            upNextEpisodeQueue = nextInSeason != nil ? episodes : []
            startAtDefaultQuality(on: server)
            start(item, presentation: .video(item), fromStart: fromStart)
            isFullScreen = true
        }
        updateRemoteControls(for: item)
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
        followingEpisode = nil

        let offline = downloads?.offlineProgress(for: entry.key)
        let resumeMs = item.placeMs(saved: offline?.startMs)

        if item.playable == .audio {
            queue = PlayQueue(items: [item])
            start(
                item,
                presentation: .music(item),
                resumeAtMs: resumeMs,
                autoplay: true,
                downloadKey: entry.key
            )
        } else {
            queue = PlayQueue(items: [item])
            start(
                item,
                presentation: .video(item),
                resumeAtMs: resumeMs,
                autoplay: true,
                downloadKey: entry.key
            )
            isFullScreen = true
        }
        updateRemoteControls(for: item)
    }

    /// Hands the lock screen's buttons to what plays now, or takes them from the last song.
    private func updateRemoteControls(for item: MediaItem) {
        guard RemoteControls.areAvailable(for: item, isInRoom: isRoomActive) else { return nowPlaying.detach() }
        nowPlaying.attach(to: controller, onNext: { [weak self] in self?.next() }, onPrevious: { [weak self] in self?.previous() })
    }

    private func start(_ item: MediaItem, presentation: Presentation, fromStart: Bool = false) {
        let scopedKey = currentScopedDownloadKey(for: item.ratingKey)
        let offline = scopedKey.flatMap { downloads?.offlineProgress(for: $0) }
        let resumeMs = fromStart ? 0 : item.placeMs(saved: offline?.startMs)
        start(
            item,
            presentation: presentation,
            resumeAtMs: resumeMs,
            autoplay: true,
            downloadKey: scopedKey
        )
    }

    /// The default quality for what the viewer opens. A quality picked in the player lasts through
    /// what follows by itself.
    private func startAtDefaultQuality(on server: VerifiedServer?) {
        if let server { quality = defaults.quality(on: server) }
    }

    /// Where the tracks chosen for `item` in the player are remembered.
    private func choiceID(for item: MediaItem, on machineIdentifier: String?) -> String? {
        guard let machineIdentifier, let part = item.firstPart?.part.id else { return nil }
        return "\(machineIdentifier)/\(part)"
    }

    private var chosenTracks: [String] { UserDefaults.standard.stringArray(forKey: Self.chosenTracksKey) ?? [] }

    /// The defaults leave this video alone from now on.
    private func rememberChosenTracks(for item: MediaItem) {
        guard let id = choiceID(for: item, on: targetServerForPlayback?.machineIdentifier ?? activeDownloadKey?.serverMachineIdentifier) else { return }
        UserDefaults.standard.set((chosenTracks.filter { $0 != id } + [id]).suffix(Self.chosenTracksLimit).map(\.self), forKey: Self.chosenTracksKey)
    }

    /// `nil` when `item` starts with the tracks it has already.
    private func preferredTracks(of item: MediaItem, on machineIdentifier: String?) -> StreamChoice? {
        guard defaults.choosesTracks, let id = choiceID(for: item, on: machineIdentifier), !chosenTracks.contains(id) else { return nil }
        let wanted = defaults.tracks(of: item, device: .device)
        return wanted == StreamChoice(item) ? nil : wanted
    }

    /// A copy on this device holds every track, so nothing has to be asked of the server.
    private func withPreferredTracks(_ copy: MediaItem, key: DownloadKey) -> MediaItem {
        preferredTracks(of: copy, on: key.serverMachineIdentifier).map(copy.selecting) ?? copy
    }

    /// `item` in full, with the tracks this device prefers, and what the server has selected where
    /// that is something else. Like a pick in the player, the tracks are saved on the server only when
    /// it makes the stream and reads them there: what other apps show does not change otherwise.
    private func withPreferredTracks(_ item: MediaItem, on server: VerifiedServer, resumeAtMs: UInt64) async -> (item: MediaItem, onServer: StreamChoice?) {
        var full = item
        do throws(PlexError) {
            full = try await PlexLibrary.metadata(context, server, ratingKey: item.ratingKey, includeMarkers: true)
            guard let wanted = preferredTracks(of: full, on: server.machineIdentifier), let part = full.firstPart?.part.id else { return (full, nil) }
            let chosen = full.selecting(wanted)
            let intent = try plan(chosen, on: server, resumeAtMs: resumeAtMs, audio: MediaStream.effectiveAudio(in: chosen.audioStreams), subtitle: chosen.subtitleStreams.first(where: \.selected))
            if case .direct = intent { return (chosen, StreamChoice(full)) }
            // A stream the server passes on as it is cannot change its tracks, so it plays the ones Plex has selected.
            guard intent.transcodeSessionID != nil else { return (full, nil) }
            try await LibraryClient.selectStreams(context, server, partID: part, audioStreamID: wanted.audioID, subtitleStreamID: wanted.subtitleID ?? 0)
            return (chosen, nil)
        } catch where error.isTransient {
            // The player says that the server does not answer.
            return (full, nil)
        } catch {
            reportNonFatal(
                error,
                key: "defaults-\(item.ratingKey)",
                userMessage: "\"\(item.title)\" plays with the audio and subtitles Plex chose, not the ones in your settings."
            )
            return (full, nil)
        }
    }

    private func plan(_ item: MediaItem, on server: VerifiedServer, resumeAtMs: UInt64, audio: MediaStream?, subtitle: MediaStream?) throws(PlexError) -> PlaybackIntent {
        let capabilities = MultiplexTokens.capabilities(for: tier)
        return try PlaybackPlanner.plan(
            identity: identity,
            server: server,
            item: item,
            decoder: controller.backend.decoder,
            offsetSeconds: Double(resumeAtMs) / 1000,
            viewport: (width: capabilities.logicalWidth, height: capabilities.logicalHeight),
            quality: quality,
            burnSubtitles: isBurningSubtitles,
            subtitleMode: subtitleDeliveryMode,
            selectedAudio: audio,
            selectedSubtitle: subtitle,
            forceHLSAudioRemux: forceHLSAudioRemux,
            tuned: tunedSession?.id
        )
    }

    private func start(
        _ item: MediaItem,
        presentation: Presentation,
        resumeAtMs: UInt64,
        autoplay: Bool,
        preserveViewing: Bool = false,
        downloadKey: DownloadKey? = nil,
        preserveTrackSelection: Bool = false
    ) {
        preparation?.cancel()
        stopRecovery()
        func begin(_ item: MediaItem, _ presentation: Presentation, onServer: StreamChoice? = nil) {
            load(
                item, presentation: presentation, resumeAtMs: resumeAtMs, autoplay: autoplay,
                preserveViewing: preserveViewing, downloadKey: downloadKey, preserveTrackSelection: preserveTrackSelection,
                onServer: onServer
            )
        }
        let picksTracks = !preserveTrackSelection && defaults.choosesTracks && item.playable == .video
        guard picksTracks || farewell != nil else { return begin(item, presentation) }
        let key = downloadKey ?? currentScopedDownloadKey(for: item.ratingKey)
        if let key, downloads?.localFileURL(for: key) != nil {
            guard picksTracks else { return begin(item, presentation) }
            let copy = withPreferredTracks(item, key: key)
            return begin(copy, .video(copy))
        }
        guard let server = targetServer(for: key) else { return begin(item, presentation) }
        // Which tracks there are has to be known before the stream is planned.
        stopActiveTranscodeSession()
        timelineTask?.cancel()
        enrichTask?.cancel()
        subtitleTask?.cancel()
        error = nil
        self.presentation = presentation
        controller.awaitItem()
        preparation = Task { [weak self] in
            let ready = picksTracks ? await self?.withPreferredTracks(item, on: server, resumeAtMs: resumeAtMs) : nil
            await self?.farewellHeard()
            guard !Task.isCancelled, let self, self.current?.ratingKey == item.ratingKey else { return }
            if let ready { begin(ready.item, .video(ready.item), onServer: ready.onServer) } else { begin(item, presentation) }
        }
    }

    private func load(
        _ item: MediaItem,
        presentation: Presentation,
        resumeAtMs: UInt64,
        autoplay: Bool,
        preserveViewing: Bool,
        downloadKey: DownloadKey?,
        preserveTrackSelection: Bool,
        onServer: StreamChoice?
    ) {
        deviceChoice = onServer.map { _ in StreamChoice(item) }
        stopActiveTranscodeSession()
        if let tunedSession, tunedSession.item.key != item.key {
            release(tunedSession)
            self.tunedSession = nil
        }
        timelineTask?.cancel()
        enrichTask?.cancel()
        subtitleTask?.cancel()
        let isSameItem = current?.ratingKey == item.ratingKey
            && (downloadKey == nil || activeDownloadKey == nil || activeDownloadKey == downloadKey)
        if !(preserveViewing && isSameItem) {
            viewing = Viewing(isAudio: item.playable == .audio)
        }

        let resolvedDownloadKey = downloadKey
            ?? (isSameItem ? activeDownloadKey : nil)
            ?? currentScopedDownloadKey(for: item.ratingKey)
        activeDownloadKey = resolvedDownloadKey
        if !isSameItem {
            let kept = resolvedDownloadKey.flatMap { downloads?.offlineProgress(for: $0) }
            reporter.opens(resolvedDownloadKey?.storageID ?? item.ratingKey, kept.map(\.known) ?? KnownPlace(item))
        }
        let targetServer = targetServer(for: resolvedDownloadKey)

        // A downloaded title starts from its file, and moves to the server only for a track or quality
        // the viewer picks while it plays.
        if trackSession.playsDownloadedFile(isReload: preserveTrackSelection, hasServer: targetServer != nil),
           let key = resolvedDownloadKey,
           let localURL = downloads?.localFileURL(for: key) {
            let mediaKind: PlaybackMedia = item.playable == .audio ? .audio : .video
            let intent = PlaybackIntent.direct(url: localURL, media: mediaKind, container: localURL.pathExtension.lowercased())
            isPlayingLocalFile = true
            trackSession.markLoaded(quality: .original)
            error = nil
            self.presentation = presentation
            if !preserveTrackSelection {
                trackSession.resetForItem(item, isLocalFile: true)
            }
            trackSession.beginLoad()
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
        let selectedAudio: MediaStream? = if preserveTrackSelection {
            selectedPlexAudioID.flatMap { id in item.audioStreams.first(where: { $0.id == id }) }
        } else {
            MediaStream.effectiveAudio(in: item.audioStreams)
        }
        let selectedSubtitle: MediaStream? = if preserveTrackSelection {
            selectedPlexSubtitleID.flatMap { id in item.subtitleStreams.first(where: { $0.id == id }) }
        } else {
            item.subtitleStreams.first(where: \.selected)
        }
        do throws(PlexError) {
            let intent = try plan(item, on: targetServer, resumeAtMs: resumeAtMs, audio: selectedAudio, subtitle: selectedSubtitle)
            isPlayingLocalFile = false
            if let sessionID = intent.transcodeSessionID {
                activeTranscodeSession = (id: sessionID, server: targetServer)
            }
            trackSession.markLoaded(quality: quality)
            error = nil
            self.presentation = presentation
            if !preserveTrackSelection {
                trackSession.resetForItem(
                    item,
                    selectedSubtitle: selectedSubtitle,
                    isLocalFile: false,
                    hasActiveTranscodeSession: intent.transcodeSessionID != nil,
                    onServer: onServer
                )
            } else if item.playable == .video, intent.transcodeSessionID != nil, selectedSubtitle != nil {
                // Keep delivery flags aligned when an incompatible container (e.g. MKV) forces transcode
                // even on `.original` quality and upgrades an active embedded subtitle to `.burn`.
                trackSession.syncForcedTranscodeSubtitleDelivery(for: selectedSubtitle)
            }
            trackSession.beginLoad()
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

    private func enrichPlaybackItem(_ item: MediaItem) {
        guard let server = targetServerForPlayback, item.playable == .video else { return }
        let context = self.context
        let ratingKey = item.ratingKey
        let existingQueue = episodeQueue
        let enrichGeneration = trackSession.generation
        enrichTask = Task { [weak self] in
            var enriched: MediaItem
            do throws(PlexError) {
                enriched = try await PlexLibrary.metadata(context, server, ratingKey: ratingKey, includeMarkers: true)
            } catch {
                guard !Task.isCancelled, self != nil else { return }
                Self.log.error("Metadata enrichment failed for \(ratingKey, privacy: .public): \(error.description, privacy: .public)")
                return
            }

            guard !Task.isCancelled,
                  let self,
                  self.current?.ratingKey == ratingKey,
                  self.targetServerForPlayback?.machineIdentifier == server.machineIdentifier else { return }
            // The tile it was opened from can be older than what the server has.
            self.reporter.opens(self.playingKey?.storageID ?? ratingKey, KnownPlace(enriched))
            // A copy on this device plays the tracks chosen here, which the server does not hear of.
            if self.isPlayingLocalFile, let key = self.activeDownloadKey { enriched = self.withPreferredTracks(enriched, key: key) }
            if let deviceChoice = self.deviceChoice { enriched = enriched.selecting(deviceChoice) }
            if case .video = self.presentation {
                self.presentation = .video(enriched)
                if self.trackSession.syncMetadataStreamsIfUnchanged(from: enriched, expectedGeneration: enrichGeneration) {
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
                self.followingEpisode = nextInSeason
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
            followingEpisode = firstEpisode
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

    // MARK: Timeline (zero swallowed errors)

    private func beginTimelineReporting(for item: MediaItem) {
        timelineTask?.cancel()
        guard item.playable != .live else { return beginLiveReporting() }
        let ratingKey = item.ratingKey
        timelineTask = Task { [weak self] in
            var reportedAt = ContinuousClock.now
            while !Task.isCancelled {
                do {
                    try await Task.sleep(for: Self.progressTick)
                } catch {
                    return
                }
                guard !Task.isCancelled, let self, self.current?.ratingKey == ratingKey else { return }
                guard self.controller.state.status == .playing else { continue }
                let turn = self.notePlayhead()
                let now = ContinuousClock.now
                if turn != nil || now - reportedAt >= Self.timelineInterval, let snapshot = self.snapshotCurrentTimeline() {
                    reportedAt = now
                    self.send(.playing, snapshot, isTurn: turn == .watched)
                }
            }
        }
    }

    /// Keeps Plex told that the channel is being watched, paused or not.
    private func beginLiveReporting() {
        guard let session = tunedSession else { return }
        timelineTask = Task { [weak self] in
            while !Task.isCancelled {
                guard let self, self.tunedSession == session else { return }
                self.report(session, self.controller.state.isUnderWay ? .playing : .paused)
                do {
                    try await Task.sleep(for: Self.timelineInterval)
                } catch {
                    return
                }
            }
        }
    }

    public func reportTimelineNow(state: TimelineState) {
        guard let snapshot = snapshotCurrentTimeline() else { return }
        send(state, snapshot)
    }

    /// What is loaded, by the key its progress is kept under.
    var playingKey: DownloadKey? {
        current.flatMap { activeDownloadKey ?? currentScopedDownloadKey(for: $0.ratingKey) }
    }

    /// Notes the playhead in the viewing. Returns the turn it took.
    private func notePlayhead() -> Viewing.Turn? {
        guard let item = current, let durationMs else { return nil }
        let turn = viewing.note(positionMs: controller.state.positionMs, durationMs: durationMs)
        if turn == .watched { onWatched?(item) }
        return turn
    }

    /// The moment of the broadcast on screen at `now`: earlier than now once a channel was paused.
    public func broadcastTime(at now: Date) -> Date {
        now.addingTimeInterval(-Double(behindLiveMs) / 1000)
    }

    var behindLiveMs: UInt64 { controller.state.behindLiveMs(at: PlaybackState.clockMs()) }

    /// Where one skip back or forward lands; `nil` when there is nowhere to go that way.
    func skipTarget(back: Bool) -> UInt64? {
        let state = controller.state
        if current?.playable == .live {
            return state.liveSkipTarget(back: back, stepMs: PlaybackClock.skipMs, at: PlaybackState.clockMs())
        }
        guard let durationMs, durationMs > 0 else { return nil }
        return PlaybackClock.skipped(from: state.positionMs, back: back, durationMs: durationMs)
    }

    /// How long the current item runs; `nil` for Live TV or when nobody knows.
    public var durationMs: UInt64? {
        guard let current, current.playable != .live else { return nil }
        let duration = effectiveDurationMs(for: current)
        return duration > 0 ? duration : nil
    }

    /// Plex's own length comes first: a stream it is still converting can claim two hours for a
    /// 24-minute episode.
    private func effectiveDurationMs(for item: MediaItem) -> UInt64 {
        if let listed = item.duration, listed > 0 { return UInt64(listed.whole) }
        return controller.state.durationMs ?? 0
    }

    private func snapshotCurrentTimeline() -> TimelineSnapshot? {
        guard let item = current, item.playable != .live else { return nil }
        let durationMs = effectiveDurationMs(for: item)
        guard durationMs > 0 else { return nil }
        let positionMs = WatchRule.reached(
            positionMs: controller.state.positionMs, durationMs: durationMs, ended: controller.state.status == .ended
        )
        return TimelineSnapshot(
            item: item,
            positionMs: positionMs,
            durationMs: durationMs,
            isWatched: WatchRule.isWatched(positionMs: positionMs, durationMs: durationMs, isAudio: viewing.isAudio),
            placeMs: viewing.placeMs,
            downloadKey: activeDownloadKey ?? currentScopedDownloadKey(for: item.ratingKey)
        )
    }

    private func flushStopped(_ snapshot: TimelineSnapshot) {
        // Nothing was watched (a lobby left before it started): never overwrite the resume point.
        guard snapshot.positionMs > 0 else { return }
        send(.stopped, snapshot)
    }

    /// Reports `snapshot` to its server, or keeps it on this device until there is one. Plex counts the
    /// view from these reports: marking the item watched as well would count a second one.
    /// - Parameter isTurn: Whether this is the report that makes the item watched.
    private func send(_ state: TimelineState, _ snapshot: TimelineSnapshot, isTurn: Bool = false) {
        // Decided now: the current server may be another one by the time the reports before this are through.
        guard let targetServer = targetServer(for: snapshot.downloadKey) else {
            keep(snapshot)
            return
        }
        // A server that takes long to answer must not cost the place when the app is closed meanwhile.
        if state != .playing { keep(snapshot) }
        let previous = lastReport
        reportCount += 1
        let number = reportCount
        let report = Task { [weak self] in
            await previous?.value
            await self?.deliver(state, snapshot, to: targetServer, isTurn: isTurn)
            self?.reports[number] = nil
        }
        lastReport = report
        reports[number] = report
        guard state == .stopped else { return }
        farewell = report
        Task { [weak self] in
            await report.value
            if self?.farewell == report { self?.farewell = nil }
        }
    }

    /// Takes back the reports a silent server has not answered. The system would deliver them whenever it is
    /// back, over what was watched elsewhere since; a place that is kept is sent only after a look at that.
    func withdrawReports() { reports.values.forEach { $0.cancel() } }

    /// Waits until the server has answered that the last title stopped. It ends every file it is sending
    /// to the account when it hears that, also one that was opened a moment too early.
    private func farewellHeard() async {
        let deadline = ContinuousClock.now + Self.farewellPatience
        while farewell != nil, ContinuousClock.now < deadline, !Task.isCancelled {
            try? await Task.sleep(for: .milliseconds(10))
        }
    }

    private func deliver(_ state: TimelineState, _ snapshot: TimelineSnapshot, to targetServer: VerifiedServer, isTurn: Bool) async {
        do throws(PlexError) {
            try await reporter.send(snapshot.report(state), id: snapshot.viewingID, context: context, server: targetServer)
            if let key = snapshot.downloadKey {
                downloads?.acknowledgeProgress(for: key, isWatched: snapshot.isWatched, positionMs: snapshot.positionMs)
            }
        } catch {
            // A place that is kept is sent once the server answers, and shows in the app meanwhile.
            if !keep(snapshot) {
                reportNonFatal(
                    error,
                    key: "timeline-\(snapshot.item.ratingKey)",
                    userMessage: "\(targetServer.name) was not told where you are in \"\(snapshot.item.title)\"."
                )
            }
            if error.isTransient { onServerSilent?() }
        }
        if state == .stopped || isTurn { onProgressCommitted?() }
    }

    /// Whether what plays comes from the server. A report that another title has stopped would end it there.
    var isStreaming: Bool { current != nil && !isPlayingLocalFile }
    /// Whether the last title's own report that it stopped is still on its way.
    var isSayingGoodbye: Bool { farewell != nil }

    /// Keeps `snapshot` on this device to send later. Returns whether it could.
    @discardableResult
    private func keep(_ snapshot: TimelineSnapshot) -> Bool {
        guard let key = snapshot.downloadKey else { return false }
        // From the end of a viewing Plex has counted already, there is nothing left to say.
        if snapshot.isWatched, !reporter.owes(snapshot.report(.stopped), id: snapshot.viewingID) { return true }
        downloads?.recordOfflineProgress(
            key: key,
            title: snapshot.item.title,
            positionMs: snapshot.positionMs,
            durationMs: snapshot.durationMs,
            isAtEnd: snapshot.isWatched,
            known: reporter.known(snapshot.viewingID)
        )
        return downloads != nil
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
        onNotice?(Problem(userMessage, details: error.description))
    }

    // MARK: Speed, Quality, Markers, Up Next, Tracks

    public func setPlaybackSpeed(_ speed: Double) {
        guard !isRoomActive else { return }
        playbackSpeed = speed
        controller.setRate(speed)
    }

    /// Plays at double speed until `endFastForward`. Never in a Watch Together room, where a local
    /// speed would pull this viewer out of sync, and never on live channels.
    func beginFastForward() {
        guard !isRoomActive, current?.playable == .video, controller.state.status == .playing else { return }
        isHoldingFastForward = true
        controller.setRate(Self.holdSpeed)
    }

    func endFastForward() {
        guard isHoldingFastForward else { return }
        isHoldingFastForward = false
        controller.setRate(playbackSpeed)
    }

    /// Switches playback quality (Original / 1080p / 720p / 480p) and reloads at the current position,
    /// serialized strictly behind any in-flight `PUT /library/parts/{id}` stream switch.
    /// Preserves existing playback and `quality` if PMS stream reconciliation fails.
    public func setQuality(_ next: PlaybackQuality) {
        let item = current
        let targetServer = targetServerForPlayback
        let isVideo: Bool = if case .video = presentation { true } else { false }
        let ratingKey = item?.ratingKey
        let serverID = targetServer?.machineIdentifier
        let reconcile: (@Sendable (TrackStreamSelection) async throws(PlexError) -> Void)? = if let item, let targetServer {
            makeReconcilePersist(for: item, server: targetServer)
        } else {
            nil
        }

        trackSession.setQuality(
            next,
            for: item,
            isVideoPresentation: isVideo,
            serverName: targetServer?.name,
            activeItem: { [weak self] in self?.current },
            isContextValid: { [weak self] in
                guard let self else { return false }
                return self.current?.ratingKey == ratingKey
                    && self.targetServerForPlayback?.machineIdentifier == serverID
            },
            reconcilePersist: reconcile,
            readLiveSnapshot: { [weak self] in
                self?.livePlaybackSnapshot() ?? LivePlaybackSnapshot(positionMs: 0, autoplay: false)
            },
            onReload: { [weak self] state, snapshot in
                guard let self, let item else { return }
                self.reloadAfterBarrier(for: item, state: state, snapshot: snapshot)
            }
        )
    }

    /// Retries loading the active item at the current position (e.g. after switching quality),
    /// serialized strictly behind any in-flight `PUT /library/parts/{id}` stream switch.
    public func retryCurrent() {
        if controller.state.isAwaitingServer { return askServerAgain() }
        streamRecovery = StreamRecovery()
        reopenStream(at: nil)
    }

    @discardableResult
    private func reopenStream(at snapshot: LivePlaybackSnapshot?) -> Task<TrackSwitchBarrierOutcome, Never>? {
        if current?.playable == .live, onRetune?() == true { return nil }
        if onRejoin?() == true { return nil }
        return retryCurrent(at: snapshot)
    }

    /// Shows `failure` over the player, which stays open.
    func fail(_ failure: PlexError) { error = failure }

    /// Opens a lost stream again where it was, such as one the server dropped in a long pause, as soon as
    /// the server is there for it. Returns `false` when what plays needs no server.
    private func recover(_ loss: StreamLoss) -> Bool {
        guard let current, !isPlayingLocalFile, let server = targetServerForPlayback else { return false }
        guard recovery == nil else { return true }
        // Every tune names its session anew, so one name stands for all of Live TV.
        streamRecovery.lost(current.playable == .live ? "live" : current.ratingKey)
        recover(loss, from: server)
        return true
    }

    /// Asks at once instead of after the pause: the server may be back.
    func askServerAgain() {
        guard controller.state.isAwaitingServer, let recovery, let server = targetServerForPlayback else { return }
        recovery.task.cancel()
        recover(recovery.loss, from: server)
    }

    private func recover(_ loss: StreamLoss, from server: VerifiedServer) {
        let context = self.context
        let task = Task { [weak self] in
            while true {
                let silence = await Discovery.check(context, server)
                guard !Task.isCancelled, let self else { return }
                if self.silence != silence { self.silence = silence }
                switch self.streamRecovery.next(loss.kind, answers: silence == nil) {
                case let .wait(pause):
                    if !self.controller.state.isAwaitingServer {
                        self.controller.awaitServer(at: loss.snapshot)
                        self.onServerSilent?()
                    }
                    do { try await Task.sleep(for: pause) } catch { return }
                case let .reopen(pause):
                    do { try await Task.sleep(for: pause) } catch { return }
                    return await self.reopen(loss)
                case .carryOn:
                    self.recovery = nil
                    return
                case .giveUp:
                    self.recovery = nil
                    // It ends there each time, so the title is shorter than its server says.
                    if loss.kind == .endedEarly {
                        self.controller.settle(.ended)
                        self.finishItem()
                    } else {
                        self.controller.settle(.failed(loss.failure))
                    }
                    return
                }
            }
        }
        recovery = (task, loss)
    }

    private func reopen(_ loss: StreamLoss) async {
        // What the viewer did meanwhile counts.
        let state = controller.state
        let place = state.isAwaitingServer ? LivePlaybackSnapshot(positionMs: state.positionMs, autoplay: state.wantsToPlay) : loss.snapshot
        // Loading ends a recovery, which this one has to survive.
        recovery = nil
        guard case .reconciliationFailed? = await reopenStream(at: place)?.value, current != nil else { return }
        _ = recover(StreamLoss(.brokeOff, at: place, failure: loss.failure))
    }

    private func stopRecovery() {
        recovery?.task.cancel()
        recovery = nil
    }

    /// Opens the current video again at `snapshot`, and returns once it is loading.
    func reopen(at snapshot: LivePlaybackSnapshot) async {
        _ = await retryCurrent(at: snapshot)?.value
    }

    @discardableResult
    private func retryCurrent(at snapshot: LivePlaybackSnapshot?) -> Task<TrackSwitchBarrierOutcome, Never>? {
        guard let item = current else { return nil }
        let ratingKey = item.ratingKey
        let downloadKey = activeDownloadKey
        let targetServer = targetServerForPlayback
        let reconcile = targetServer.flatMap { makeReconcilePersist(for: item, server: $0) }

        return trackSession.retryCurrent(
            for: item,
            serverName: targetServer?.name,
            hasMatchingServer: { [weak self] in self?.targetServerForPlayback != nil },
            activeItem: { [weak self] in self?.current },
            isContextValid: { [weak self] in
                guard let self else { return false }
                return self.current?.ratingKey == ratingKey && self.activeDownloadKey == downloadKey
            },
            reconcilePersist: reconcile,
            readLiveSnapshot: { [weak self] in
                snapshot ?? LivePlaybackSnapshot(positionMs: self?.controller.state.positionMs ?? 0, autoplay: true)
            },
            onReload: { [weak self] state, snapshot in
                guard let self else { return }
                self.reloadAfterBarrier(for: item, state: state, snapshot: snapshot)
            }
        )
    }

    public func dismissUpNext() {
        upNextDismissed = true
        cancelUpNextCountdown()
    }

    /// Plays what the viewer queued next, else the following episode. In a room everybody goes along.
    public func playUpNext() {
        guard let next = upNextItem else { return }
        if isRoomActive {
            goOnInRoom?(next, .asked)
            return
        }
        if queuedVideo != nil {
            playQueued(at: 0)
        } else {
            let season = upNextEpisodeQueue.isEmpty ? episodeQueue : upNextEpisodeQueue
            queue = PlayQueue(items: [next])
            startNextVideo(next, in: season)
        }
    }

    /// Plays the item `offset` places into the queue, passing over the ones before it.
    func playQueued(at offset: Int) {
        guard var queue, queue.jump(toUpNext: offset) else { return }
        if case .video = presentation {
            self.queue = queue
            startNextVideo(queue.current, in: [])
        } else {
            let outgoing = snapshotCurrentTimeline()
            if let outgoing { flushStopped(outgoing) }
            self.queue = queue
            start(queue.current, presentation: .music(queue.current))
        }
    }

    func removeQueued(at offset: Int) {
        queue?.removeUpNext(at: offset)
        if !startsNextByItself { cancelUpNextCountdown() }
    }

    private func startNextVideo(_ next: MediaItem, in season: [MediaItem]) {
        // Snapshot the outgoing item synchronously BEFORE mutating `current` or loading `next`
        // so the stopped timeline report never overwrites with position 0 or the next episode's key.
        let outgoing = snapshotCurrentTimeline()
        cancelUpNextCountdown()
        if let outgoing { flushStopped(outgoing) }
        upNextDismissed = false
        resetTrackSwitchState()
        activeDownloadKey = nil
        sidecarSubtitles = nil
        episodeQueue = season
        let following = Self.nextEpisode(after: next, in: season)
        followingEpisode = following
        upNextEpisodeQueue = following != nil ? season : []
        start(next, presentation: .video(next))
    }

    private func startUpNextPostEndCountdown() {
        cancelUpNextCountdown()
        guard startsNextByItself, !isRoomActive, !upNextDismissed, upNextItem != nil else { return }
        upNextPostEndRemaining = Self.upNextPostEndCountdownSeconds
        upNextCountdownTask = Task { [weak self] in
            while !Task.isCancelled {
                do {
                    try await Task.sleep(for: .seconds(1))
                } catch {
                    return
                }
                guard !Task.isCancelled, let self else { return }
                // Seeking back from the end resumes this video, so the next one no longer follows.
                guard !self.isRoomActive, !self.upNextDismissed, self.upNextItem != nil, self.controller.state.status == .ended else {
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
        let targetServer = targetServerForPlayback
        let partID = item.firstPart?.part.id
        let ratingKey = item.ratingKey
        let serverID = targetServer?.machineIdentifier
        let persist: (@Sendable (TrackStreamSelection) async throws(PlexError) -> Void)? = if let targetServer {
            makeReconcilePersist(for: item, server: targetServer)
        } else {
            nil
        }

        trackSession.selectAudioStream(
            streamID,
            in: item,
            nativeAudioTracks: controller.state.audioTracks.map(\.descriptor),
            nativeSubtitleTracks: controller.state.subtitleTracks.map(\.descriptor),
            partID: partID,
            decoder: controller.backend.decoder,
            isTranscoding: { [weak self] in self?.activeTranscodeSession != nil },
            isContextValid: { [weak self] in
                guard let self else { return false }
                return self.current?.ratingKey == ratingKey
                    && self.targetServerForPlayback?.machineIdentifier == serverID
            },
            persist: persist,
            readLiveSnapshot: { [weak self] in
                self?.livePlaybackSnapshot() ?? LivePlaybackSnapshot(positionMs: 0, autoplay: false)
            },
            onLocalAudioSelect: { [weak self] trackID in
                self?.controller.selectAudioTrack(id: trackID)
            },
            onCommitted: { [weak self] state in
                guard let self, let targetServer else { return }
                self.rememberChosenTracks(for: item)
                self.applyCommittedLocalTracks(for: state, item: self.current ?? item, server: targetServer)
            },
            onReload: { [weak self] state, snapshot in
                guard let self, let targetServer else { return }
                self.rememberChosenTracks(for: item)
                self.reloadAfterTrackSwitch(for: item, server: targetServer, state: state, snapshot: snapshot)
            }
        )
    }

    /// Persists a Plex subtitle stream selection (`nil` = Off, sent as `0`):
    /// - External text subtitles (`stream.key`) load client-side WebVTT/SRT cues with zero reload when not burning.
    /// - Bitmap/image subtitles (PGS/VobSub) force HLS transcode with server burn-in (`subtitles=burn`).
    /// - Embedded text subtitles switch natively in `AVMediaSelectionGroup` when matched, or force
    ///   HLS transcode with `subtitles=burn` and a fresh transcode session UUID.
    public func selectPlexSubtitleStream(_ streamID: Int?) {
        guard let item = current else { return }
        let targetServer = targetServerForPlayback
        let partID = item.firstPart?.part.id
        let ratingKey = item.ratingKey
        let serverID = targetServer?.machineIdentifier
        let persist: (@Sendable (TrackStreamSelection) async throws(PlexError) -> Void)? = if let targetServer {
            makeReconcilePersist(for: item, server: targetServer)
        } else {
            nil
        }

        trackSession.selectSubtitleStream(
            streamID,
            in: item,
            nativeSubtitleTracks: controller.state.subtitleTracks.map(\.descriptor),
            partID: partID,
            isTranscoding: { [weak self] in self?.activeTranscodeSession != nil },
            isContextValid: { [weak self] in
                guard let self else { return false }
                return self.current?.ratingKey == ratingKey
                    && self.targetServerForPlayback?.machineIdentifier == serverID
            },
            persist: persist,
            readLiveSnapshot: { [weak self] in
                self?.livePlaybackSnapshot() ?? LivePlaybackSnapshot(positionMs: 0, autoplay: false)
            },
            onLocalSubtitleSelect: { [weak self] trackID in
                guard let self else { return }
                self.subtitleTask?.cancel()
                self.sidecarSubtitles = nil
                self.controller.selectSubtitleTrack(id: trackID)
            },
            onCommitted: { [weak self] state in
                guard let self, let targetServer else { return }
                self.rememberChosenTracks(for: item)
                self.applyCommittedLocalTracks(for: state, item: self.current ?? item, server: targetServer)
            },
            onReload: { [weak self] state, snapshot in
                guard let self, let targetServer else { return }
                self.rememberChosenTracks(for: item)
                self.reloadAfterTrackSwitch(for: item, server: targetServer, state: state, snapshot: snapshot)
            }
        )
    }

    private func applyVisibleTrackState(_ visible: PlayerVisibleTrackState) {
        if selectedPlexAudioID != visible.selectedAudioID {
            selectedPlexAudioID = visible.selectedAudioID
        }
        if selectedPlexSubtitleID != visible.selectedSubtitleID {
            selectedPlexSubtitleID = visible.selectedSubtitleID
        }
        if isBurningSubtitles != visible.isBurningSubtitles {
            isBurningSubtitles = visible.isBurningSubtitles
        }
        if quality != visible.quality {
            quality = visible.quality
        }
    }

    private func resetTrackSwitchState(_ state: TrackSwitchState = TrackSwitchState()) {
        trackSession.reset(to: state)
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

    private func handleTracksLoaded() {
        trackSession.markTracksLoaded()
        applyNativeTracksAfterLoad()
    }

    private func applyNativeTracksAfterLoad() {
        guard case let .video(item) = presentation else { return }

        let nativeAudioTracks = controller.state.audioTracks
        let selectedNativeAudioIDs = Set(nativeAudioTracks.filter(\.isSelected).map(\.id))
        let audioAction = trackSession.evaluateAudioTracks(
            plexAudioStreams: item.audioStreams,
            nativeAudioTracks: nativeAudioTracks.map(\.descriptor),
            selectedNativeAudioIDs: selectedNativeAudioIDs,
            hasActiveTranscodeSession: activeTranscodeSession != nil,
            isLocalFile: isPlayingLocalFile,
            canTriggerAudioRemuxFallback: targetServerForPlayback != nil && item.playable != .live && !isPlayingLocalFile
        )

        switch audioAction {
        case .none:
            break
        case let .selectNativeAudio(trackID):
            controller.selectAudioTrack(id: trackID)
        case let .triggerAudioRemuxFallback(audioID):
            if triggerOneShotAudioRemuxFallback(for: item, audioID: audioID) {
                return
            }
        case let .unavailableNatively(audioID, streamLabel):
            trackSession.reportUnavailableNativeAudio(for: item, audioID: audioID, streamLabel: streamLabel)
        }

        applyNativeSubtitlesAfterLoad(for: item)
    }

    private func applyNativeSubtitlesAfterLoad(for item: MediaItem) {
        let nativeSubtitleTracks = controller.state.subtitleTracks
        let selectedNativeSubtitleIDs = Set(nativeSubtitleTracks.filter(\.isSelected).map(\.id))
        let action = trackSession.evaluateSubtitleTracks(
            plexSubtitleStreams: item.subtitleStreams,
            nativeSubtitleTracks: nativeSubtitleTracks.map(\.descriptor),
            selectedNativeSubtitleIDs: selectedNativeSubtitleIDs,
            hasActiveTranscodeSession: activeTranscodeSession != nil,
            canTriggerBurnFallback: targetServerForPlayback != nil && item.playable != .live && !isPlayingLocalFile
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

    @discardableResult
    private func triggerOneShotAudioRemuxFallback(for item: MediaItem, audioID: Int) -> Bool {
        guard let targetServer = targetServerForPlayback,
              case .video = presentation,
              item.playable != .live,
              !isPlayingLocalFile
        else { return false }

        let ratingKey = item.ratingKey
        let serverID = targetServer.machineIdentifier
        let reconcile = makeReconcilePersist(for: item, server: targetServer)

        trackSession.triggerOneShotAudioRemuxFallback(
            for: item,
            audioID: audioID,
            serverName: targetServer.name,
            activeItem: { [weak self] in self?.current },
            isContextValid: { [weak self] in
                guard let self else { return false }
                return self.current?.ratingKey == ratingKey
                    && self.targetServerForPlayback?.machineIdentifier == serverID
            },
            reconcilePersist: reconcile,
            readLiveSnapshot: { [weak self] in
                self?.livePlaybackSnapshot() ?? LivePlaybackSnapshot(positionMs: 0, autoplay: false)
            },
            onReload: { [weak self] state, snapshot in
                guard let self else { return }
                self.reloadAfterBarrier(for: item, state: state, snapshot: snapshot)
            },
            onReconciliationFailed: { [weak self] barrierGeneration in
                guard let self,
                      case let .video(currentItem) = self.presentation,
                      currentItem.ratingKey == ratingKey,
                      self.targetServerForPlayback?.machineIdentifier == serverID,
                      self.trackSession.generation == barrierGeneration
                else { return }
                self.applyNativeSubtitlesAfterLoad(for: currentItem)
            }
        )
        return true
    }

    private func triggerOneShotBurnFallback(for item: MediaItem, subtitleID: Int) {
        guard let targetServer = targetServerForPlayback,
              case .video = presentation,
              item.playable != .live
        else { return }

        let ratingKey = item.ratingKey
        let serverID = targetServer.machineIdentifier
        let reconcile = makeReconcilePersist(for: item, server: targetServer)

        trackSession.triggerOneShotBurnFallback(
            for: item,
            subtitleID: subtitleID,
            serverName: targetServer.name,
            isContextValid: { [weak self] in
                guard let self else { return false }
                return self.current?.ratingKey == ratingKey
                    && self.targetServerForPlayback?.machineIdentifier == serverID
            },
            reconcilePersist: reconcile,
            readLiveSnapshot: { [weak self] in
                self?.livePlaybackSnapshot() ?? LivePlaybackSnapshot(positionMs: 0, autoplay: false)
            },
            onReload: { [weak self] state, snapshot in
                guard let self else { return }
                self.reloadAfterBarrier(for: item, state: state, snapshot: snapshot)
            }
        )
    }

    private func reloadAfterBarrier(for item: MediaItem, state: TrackSwitchState, snapshot: LivePlaybackSnapshot) {
        let activeItem = current ?? item
        if state.isBurningSubtitles {
            subtitleTask?.cancel()
            sidecarSubtitles = nil
            controller.selectSubtitleTrack(id: nil)
        }
        start(
            activeItem,
            presentation: presentation,
            resumeAtMs: snapshot.positionMs,
            autoplay: snapshot.autoplay,
            preserveViewing: true,
            preserveTrackSelection: true
        )
    }

    private func reloadAfterTrackSwitch(
        for item: MediaItem,
        server targetServer: VerifiedServer,
        state: TrackSwitchState,
        snapshot: LivePlaybackSnapshot
    ) {
        subtitleTask?.cancel()
        sidecarSubtitles = nil
        controller.selectSubtitleTrack(id: nil)
        let activeItem = current ?? item
        start(
            activeItem,
            presentation: presentation,
            resumeAtMs: snapshot.positionMs,
            autoplay: snapshot.autoplay,
            preserveViewing: true,
            preserveTrackSelection: true
        )
        if !state.isBurningSubtitles,
           let subID = state.selectedSubtitleID,
           let stream = activeItem.subtitleStreams.first(where: { $0.id == subID }),
           stream.isSidecarTextSubtitle,
           let key = stream.key {
            loadSidecarSubtitle(streamID: subID, key: key, server: targetServer)
        }
    }

    private func livePlaybackSnapshot() -> LivePlaybackSnapshot {
        let autoplay = switch controller.state.status {
        // Whoever picks another quality for a video that stopped wants to go on watching.
        case .playing, .loading, .failed: true
        case .idle, .paused, .ended: false
        }
        return LivePlaybackSnapshot(positionMs: controller.state.positionMs, autoplay: autoplay)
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
                    userMessage: "The subtitles could not be loaded from \(server.name), so none are shown. Pick them again."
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

    /// Back to the beginning of the song, or within its first seconds to the one before it.
    public func previous() {
        guard var queue else { return }
        guard queue.canGoBack, controller.state.positionMs <= Self.restartsAfterMs else { return controller.seek(toMs: 0) }
        let outgoing = snapshotCurrentTimeline()
        if let outgoing { flushStopped(outgoing) }
        queue.previous()
        self.queue = queue
        start(queue.current, presentation: .music(queue.current))
    }

    /// Previous starts the song over once it is past this.
    private static let restartsAfterMs: UInt64 = 3_000

    /// Adds items after the current one (`next`) or at the end of the queue.
    func enqueue(_ items: [MediaItem], next: Bool) {
        queue?.enqueue(items, next: next)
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
        stopRecovery()
        if let outgoing = snapshotCurrentTimeline() {
            flushStopped(outgoing)
        }
        stopActiveTranscodeSession()
        if let tunedSession {
            release(tunedSession)
            self.tunedSession = nil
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
        followingEpisode = nil
        upNextDismissed = false
        playbackSpeed = 1.0
        isHoldingFastForward = false
        resetTrackSwitchState()
        sidecarSubtitles = nil
        preparation?.cancel()
        activeDownloadKey = nil
        isPlayingLocalFile = false
        isFullScreen = false
    }

    /// Refreshes lock-screen metadata; called from the mini-player's timeline.
    public func publishNowPlaying() {
        guard case let .music(track) = presentation else { return }
        nowPlaying.update(title: track.title, artist: track.grandparentTitle, state: controller.state)
    }

    /// Returns whether it was the end, and not a server that went away.
    private func itemEnded() -> Bool {
        if let current, current.playable != .live, let listed = current.duration, listed > 0,
           WatchRule.endsEarly(positionMs: controller.state.positionMs, durationMs: UInt64(listed.whole)),
           recover(StreamLoss(.endedEarly, at: LivePlaybackSnapshot(positionMs: controller.state.positionMs, autoplay: true))) {
            return false
        }
        finishItem()
        return true
    }

    private func finishItem() {
        stopActiveTranscodeSession()
        if case .music = presentation {
            next()
            return
        }
        if let item = current, item.playable != .live {
            if let snapshot = snapshotCurrentTimeline() {
                if snapshot.isWatched { onWatched?(item) }
                flushStopped(snapshot)
            }
            if let next = upNextItem, !upNextDismissed {
                // A room counted down before the end, and whoever stays there waits for nobody.
                if !isRoomActive { startUpNextPostEndCountdown() } else if autoPlaysNextEpisode { goOnInRoom?(next, .due) }
            }
            // Nothing follows, and there is no player open to say so on.
            if isMinimized, upNextCountdownTask == nil { stop() }
        }
    }
}
#endif
