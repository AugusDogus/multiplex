#if os(iOS) || os(tvOS)
import AVFoundation
#if os(iOS)
import AVKit
#endif
import CoreMedia
import MultiplexCore
import Observation
import os

/// Native AVPlayer backend: Direct Play of Apple-native files, HLS (VOD transcode, audio and
/// Live TV), AirPlay external playback and Picture-in-Picture.
@MainActor
@Observable
public final class AVPlayerPlaybackEngine: PlaybackController {
    public let backend = PlaybackBackend.avFoundation
    public private(set) var state = PlaybackState()
    @ObservationIgnored public var onEnded: (@MainActor () -> Bool)?
    @ObservationIgnored public var onTracksLoaded: (@MainActor () -> Void)?
    @ObservationIgnored public var onStreamLost: (@MainActor (StreamLoss) -> Bool)?
    @ObservationIgnored public let player = AVPlayer()
    @ObservationIgnored private var timeObserver: Any?
    @ObservationIgnored private var endObserver: (any NSObjectProtocol)?
    @ObservationIgnored private var lostObservers: [any NSObjectProtocol] = []
    @ObservationIgnored private var readyObserver: NSKeyValueObservation?
    /// Time stands still while paused, so a player waiting in a lobby learns that it has buffered
    /// enough from these, not from the time observer.
    @ObservationIgnored private var bufferObservers: [NSKeyValueObservation] = []
    @ObservationIgnored private var hdrTask: Task<Void, Never>?
    /// The server must decide how to transcode before the player opens the stream.
    @ObservationIgnored private var decisionTask: Task<Void, Never>?
    @ObservationIgnored private var isAwaitingDecision = false
    @ObservationIgnored private var tracksTask: Task<Void, Never>?
    @ObservationIgnored private var starvationTask: Task<Void, Never>?
    /// For video the server sends as it is. Everything here but AVPlayer itself counts in the film's time.
    @ObservationIgnored private var clock: PieceClock?
    @ObservationIgnored private var journey: Task<Void, Never>?
    @ObservationIgnored private var audibleGroup: AVMediaSelectionGroup?
    @ObservationIgnored private var legibleGroup: AVMediaSelectionGroup?
    @ObservationIgnored private var fallbackAudioTracks: [MediaTrackOption] = []
    @ObservationIgnored private var loadGeneration: UInt64 = 0
    @ObservationIgnored private var isLive = false
    @ObservationIgnored private var pendingResumeSeekMs: UInt64?
    @ObservationIgnored private var pendingAutoplay = false
    /// The resume point from load until the player has reached it. Reported as the position
    /// meanwhile: a track switch reloading in between must carry it on, not the start.
    @ObservationIgnored private var resumeTargetMs: UInt64?
    /// Where the viewer last seeked, until the player gets there. A stream that dies on the way
    /// falls back to where it was, so this is the only record of where they wanted to be.
    @ObservationIgnored private var seekTargetMs: UInt64?
    #if os(iOS)
    @ObservationIgnored private var pipController: AVPictureInPictureController?
    @ObservationIgnored private var pipPossibleObserver: NSKeyValueObservation?
    @ObservationIgnored private var pipActiveObserver: NSKeyValueObservation?
    #endif
    /// How AVFoundation's error log writes HTTP 404.
    private static let notFoundStatus = -12938

    private static let log = Logger(subsystem: "gg.multiplex", category: "AVPlayerPlaybackEngine")

    public init() {
        player.allowsExternalPlayback = true
        #if os(iOS)
        player.audiovisualBackgroundPlaybackPolicy = .continuesIfPossible
        #endif
    }

    /// AVPlayer must not outlive its observers: removing them here keeps a deallocated engine
    /// from leaving a periodic time observer or notification block registered.
    isolated deinit {
        removeObservers()
        #if os(iOS)
        detachPictureInPicture()
        #endif
    }

    private func removeObservers() {
        hdrTask?.cancel()
        hdrTask = nil
        decisionTask?.cancel()
        decisionTask = nil
        tracksTask?.cancel()
        tracksTask = nil
        starvationTask?.cancel()
        starvationTask = nil
        journey?.cancel()
        journey = nil
        clock = nil
        audibleGroup = nil
        legibleGroup = nil
        fallbackAudioTracks = []
        readyObserver?.invalidate()
        readyObserver = nil
        bufferObservers = []
        if let timeObserver { player.removeTimeObserver(timeObserver) }
        timeObserver = nil
        if let endObserver { NotificationCenter.default.removeObserver(endObserver) }
        endObserver = nil
        lostObservers.forEach(NotificationCenter.default.removeObserver)
        lostObservers = []
    }

    #if os(iOS)
    /// Binds an `AVPictureInPictureController` to the live `AVPlayerLayer` when supported.
    public func attachPictureInPicture(to playerLayer: AVPlayerLayer) {
        guard AVPictureInPictureController.isPictureInPictureSupported() else {
            if state.isPictureInPicturePossible { state.isPictureInPicturePossible = false }
            if state.isPictureInPictureActive { state.isPictureInPictureActive = false }
            return
        }
        if pipController?.playerLayer === playerLayer { return }
        detachPictureInPicture()
        guard let controller = AVPictureInPictureController(playerLayer: playerLayer) else { return }
        controller.canStartPictureInPictureAutomaticallyFromInline = true
        pipController = controller
        pipPossibleObserver = controller.observe(\.isPictureInPicturePossible, options: [.initial, .new]) { [weak self] _, change in
            let possible = change.newValue ?? false
            Task { @MainActor [weak self] in
                guard let self, self.state.isPictureInPicturePossible != possible else { return }
                self.state.isPictureInPicturePossible = possible
            }
        }
        pipActiveObserver = controller.observe(\.isPictureInPictureActive, options: [.initial, .new]) { [weak self] _, change in
            let active = change.newValue ?? false
            Task { @MainActor [weak self] in
                guard let self, self.state.isPictureInPictureActive != active else { return }
                self.state.isPictureInPictureActive = active
            }
        }
    }

    private func detachPictureInPicture() {
        pipPossibleObserver?.invalidate()
        pipPossibleObserver = nil
        pipActiveObserver?.invalidate()
        pipActiveObserver = nil
        if pipController?.isPictureInPictureActive == true {
            pipController?.stopPictureInPicture()
        }
        pipController = nil
        state.isPictureInPicturePossible = false
        state.isPictureInPictureActive = false
    }

    public func togglePictureInPicture() {
        guard let pipController else { return }
        if pipController.isPictureInPictureActive {
            pipController.stopPictureInPicture()
        } else if pipController.isPictureInPicturePossible {
            pipController.startPictureInPicture()
        }
    }
    #endif

    public func load(_ intent: PlaybackIntent, resumeAtMs: UInt64, autoplay: Bool) {
        stop()
        guard let source = intent.playableSource(resumeAtMs: resumeAtMs) else {
            state.status = .failed("Photos open in the lightbox, not the player.")
            return
        }
        activateAudioSession(isAudio: {
            if case .direct(_, .audio, _) = intent { return true }
            if case .hls(_, .audio, _, _) = intent { return true }
            return false
        }())

        loadGeneration &+= 1
        let generation = loadGeneration
        isLive = source.isLive
        let isFile = if case .direct = intent { !source.url.isFileURL } else { false }

        let item = AVPlayerItem(url: source.url)
        if let subtitleRule = Self.makeNativeSubtitleStyleRule() {
            item.textStyleRules = [subtitleRule]
        }
        if intent.mayCopyVideo { clock = PieceClock(item, opensAtMs: source.startMs) }
        let decision = intent.transcodeDecisionURL
        if decision == nil { player.replaceCurrentItem(with: item) }
        let pipPossible = state.isPictureInPicturePossible
        let pipActive = state.isPictureInPictureActive
        state = PlaybackState()
        state.status = .loading
        state.wantsToPlay = autoplay
        state.isPictureInPicturePossible = pipPossible
        state.isPictureInPictureActive = pipActive

        // The single resume seek waits for `.readyToPlay`, as an earlier one is dropped. It is absolute
        // for HLS transcodes too: PMS prepares them from the resume point but lists the whole title.
        pendingResumeSeekMs = source.startMs > 0 ? source.startMs : nil
        isAwaitingDecision = decision != nil
        pendingAutoplay = source.startMs > 0 || isAwaitingDecision ? autoplay : false
        resumeTargetMs = pendingResumeSeekMs
        state.positionMs = source.startMs

        timeObserver = player.addPeriodicTimeObserver(forInterval: CMTime(value: 1, timescale: 4), queue: .main) { [weak self] time in
            MainActor.assumeIsolated { self?.tick(time) }
        }
        readyObserver = item.observe(\.status, options: [.initial, .new]) { [weak self] _, _ in
            Task { @MainActor [weak self] in
                guard let self, self.loadGeneration == generation else { return }
                let status = self.player.currentItem?.status ?? .unknown
                self.handleItemStatus(status, generation: generation)
            }
        }
        bufferObservers = [\.isPlaybackLikelyToKeepUp, \.isPlaybackBufferFull].map { (path: KeyPath<AVPlayerItem, Bool>) in
            item.observe(path, options: [.new]) { [weak self] _, _ in
                Task { @MainActor [weak self] in
                    guard let self, self.loadGeneration == generation else { return }
                    self.tick(self.player.currentTime())
                }
            }
        }
        endObserver = NotificationCenter.default.addObserver(
            forName: AVPlayerItem.didPlayToEndTimeNotification,
            object: item,
            queue: .main
        ) { [weak self] _ in
            MainActor.assumeIsolated {
                guard let self, self.loadGeneration == generation else { return }
                self.state.status = .ended
                if self.onEnded?() == false { self.state.status = .loading }
            }
        }
        // PMS drops a transcode that sat paused for a few minutes, and answers its segments with 404.
        // The item's status and error stay clear. It logs the 404 at once, but reports the failure only
        // after most of a minute of retries. A live channel's old segments are 404 as a matter of course.
        if !source.isLive {
            lostObservers.append(NotificationCenter.default.addObserver(
                forName: AVPlayerItem.newErrorLogEntryNotification,
                object: item,
                queue: .main
            ) { [weak self] _ in
                MainActor.assumeIsolated {
                    guard let self, self.loadGeneration == generation,
                          self.player.currentItem?.errorLog()?.events.last?.errorStatusCode == Self.notFoundStatus
                    else { return }
                    let isUnderWay = self.player.timeControlStatus != .paused || self.state.isHeld || self.pendingAutoplay
                    _ = self.onStreamLost?(StreamLoss(.brokeOff, at: self.lostSnapshot(autoplay: isUnderWay)))
                }
            })
        }
        lostObservers.append(NotificationCenter.default.addObserver(
            forName: AVPlayerItem.failedToPlayToEndTimeNotification,
            object: item,
            queue: .main
        ) { [weak self] notification in
            let cause = notification.userInfo?[AVPlayerItemFailedToPlayToEndTimeErrorKey] as? any Error
            let failure = Problem.stopped(by: cause)
            MainActor.assumeIsolated {
                guard let self, self.loadGeneration == generation else { return }
                Self.log.error("Stream lost: \(failure.details ?? "", privacy: .public)")
                self.lose(.brokeOff, failure)
            }
        })
        starvationTask = Task { [weak self] in
            var starvation = Starvation(), cut = Starvation(patience: Starvation.cutFile), doubt = Starvation(patience: Starvation.doubt)
            var isDoubted = false
            while true {
                do { try await Task.sleep(for: .seconds(1)) } catch { return }
                guard let self, self.loadGeneration == generation else { return }
                let isWaiting = self.state.isUnderWay && self.state.isBuffering && !self.isAwaitingDecision
                let bufferedMs = self.reading.bufferedMs.last?.upperBound
                // Only once some of it is here: a server may have to wake its disk first.
                if cut.isStarved(isWaiting: isWaiting && isFile && bufferedMs != nil, bufferedMs: bufferedMs), self.onStreamLost?(StreamLoss(.brokeOff, at: self.lostSnapshot(autoplay: true))) == true { return }
                let isInDoubt = doubt.isStarved(isWaiting: isWaiting, bufferedMs: bufferedMs)
                if isInDoubt, !isDoubted { _ = self.onStreamLost?(StreamLoss(.silent, at: self.lostSnapshot(autoplay: self.state.wantsToPlay))) }
                isDoubted = isInDoubt
                let isStarved = starvation.isStarved(isWaiting: isWaiting, bufferedMs: bufferedMs)
                if self.state.isStarved != isStarved { self.state.isStarved = isStarved }
            }
        }
        if let decision {
            decisionTask = Task { [weak self] in
                let failure = await TranscodeDecision.request(decision)
                guard !Task.isCancelled, let self, self.loadGeneration == generation else { return }
                self.isAwaitingDecision = false
                if let failure {
                    return self.lose(self.isLive ? .brokeOff : .neverOpened, failure)
                }
                self.player.replaceCurrentItem(with: item)
                if !source.isLive { self.detectHDR(source.url, generation: generation) }
            }
            return
        }
        if !source.isLive { detectHDR(source.url, generation: generation) }
        if source.startMs == 0 && autoplay {
            player.play()
        }
    }

    private func lostSnapshot(autoplay: Bool) -> LivePlaybackSnapshot {
        LivePlaybackSnapshot(positionMs: seekTargetMs ?? state.positionMs, autoplay: autoplay)
    }

    /// Hands a lost stream over, or shows that it failed when nobody takes it.
    private func lose(_ kind: StreamLoss.Kind, _ failure: Problem) {
        // It may have failed on its way to where the viewer was. That stays the place while somebody looks after it.
        let place = LivePlaybackSnapshot(positionMs: resumeTargetMs ?? lostSnapshot(autoplay: true).positionMs, autoplay: state.wantsToPlay)
        state.positionMs = place.positionMs
        guard onStreamLost?(StreamLoss(kind, at: place, failure: failure)) != true else { return }
        settle(.failed(failure))
    }

    public func awaitServer(at place: LivePlaybackSnapshot) {
        settle(.loading)
        state.isAwaitingServer = true
        state.isBuffering = true
        state.positionMs = place.positionMs
        state.wantsToPlay = place.autoplay
    }

    public func settle(_ status: PlaybackStatus) {
        // Nothing more is heard of the old stream. Its item stays, for its picture.
        loadGeneration &+= 1
        removeObservers()
        player.pause()
        pendingResumeSeekMs = nil
        resumeTargetMs = nil
        seekTargetMs = nil
        pendingAutoplay = false
        isAwaitingDecision = false
        state.isAwaitingServer = false
        state.isStarved = false
        state.isSeeking = false
        state.isHeld = false
        state.isBuffering = false
        state.isReadyToPlay = false
        state.status = status
    }

    private func detectHDR(_ url: URL, generation: UInt64) {
        hdrTask = Task { [weak self] in
            let isHDR = await Self.containsHDR(url)
            guard !Task.isCancelled, let self, self.loadGeneration == generation else { return }
            self.state.isHDR = isHDR
        }
    }

    private func handleItemStatus(_ status: AVPlayerItem.Status, generation: UInt64) {
        switch status {
        case .readyToPlay:
            state.isReadyToPlay = true
            updateVideoAspectRatio()
            refreshMediaTracks()
            if let resumeMs = pendingResumeSeekMs {
                pendingResumeSeekMs = nil
                resumeTargetMs = resumeMs
                if let clock { return travel(toMs: resumeMs, by: clock) }
                let target = CMTime(value: CMTimeValue(resumeMs), timescale: 1000)
                player.seek(to: target, toleranceBefore: .zero, toleranceAfter: .zero) { [weak self] _ in
                    Task { @MainActor [weak self] in
                        guard let self, self.loadGeneration == generation, self.resumeTargetMs == resumeMs else { return }
                        self.resumeTargetMs = nil
                        self.state.positionMs = resumeMs
                        self.state.sampledAtMs = PlaybackState.clockMs()
                        self.playIfPending()
                    }
                }
            } else {
                playIfPending()
            }
        case .failed:
            // A channel that did not open the first time often does the second, once the tuner is ready.
            let kind: StreamLoss.Kind = isLive || state.isReadyToPlay ? .brokeOff : .neverOpened
            state.isReadyToPlay = false
            lose(kind, .stopped(by: player.currentItem?.error))
        case .unknown:
            state.isReadyToPlay = false
        @unknown default:
            state.isReadyToPlay = false
        }
    }

    /// Goes to a place that is not loaded, by a clock that is only known once it is. Nothing plays until then.
    private func travel(toMs positionMs: UInt64, by clock: PieceClock) {
        let generation = loadGeneration
        journey?.cancel()
        journey = Task { [weak self, player] in
            await clock.go(to: Double(positionMs) / 1000, with: player)
            guard !Task.isCancelled, let self, self.loadGeneration == generation, self.resumeTargetMs == positionMs else { return }
            self.resumeTargetMs = nil
            self.seekTargetMs = nil
            self.state.isSeeking = false
            self.state.positionMs = positionMs
            self.state.sampledAtMs = PlaybackState.clockMs()
            self.playIfPending()
        }
    }

    private func playIfPending() {
        guard pendingAutoplay, !state.isHeld else { return }
        pendingAutoplay = false
        player.play()
    }

    public func play() {
        state.wantsToPlay = true
        state.isHeld = false
        if state.isAwaitingServer { return }
        if resumeTargetMs != nil || isAwaitingDecision {
            pendingAutoplay = true
            return
        }
        player.play()
    }

    public func pause() {
        state.wantsToPlay = false
        state.isHeld = false
        pendingAutoplay = false
        player.pause()
    }

    public func seek(toMs positionMs: UInt64) {
        if state.isAwaitingServer {
            state.positionMs = positionMs
            return
        }
        if !state.isReadyToPlay {
            pendingResumeSeekMs = positionMs
            resumeTargetMs = positionMs
            state.positionMs = positionMs
            state.sampledAtMs = PlaybackState.clockMs()
            return
        }
        pendingResumeSeekMs = nil
        journey?.cancel()
        if let clock, !clock.holds(Double(positionMs) / 1000) {
            pendingAutoplay = pendingAutoplay || player.timeControlStatus != .paused || state.isHeld
            player.pause()
            seekTargetMs = positionMs
            resumeTargetMs = positionMs
            state.isSeeking = true
            state.status = state.status.afterSeek
            state.positionMs = positionMs
            state.sampledAtMs = PlaybackState.clockMs()
            return travel(toMs: positionMs, by: clock)
        }
        resumeTargetMs = nil
        playIfPending()
        seekTargetMs = positionMs
        state.isSeeking = true
        let generation = loadGeneration
        let target = CMTime(seconds: Double(positionMs) / 1000 + (clock?.ahead ?? 0), preferredTimescale: 1000)
        player.seek(to: target, toleranceBefore: .zero, toleranceAfter: .zero) { [weak self] finished in
            Task { @MainActor [weak self] in
                guard let self, self.loadGeneration == generation, self.seekTargetMs == positionMs else { return }
                self.state.isSeeking = false
                self.tick(self.player.currentTime())
                if finished { self.seekTargetMs = nil }
            }
        }
        state.status = state.status.afterSeek
        let nowMs = PlaybackState.clockMs()
        if isLive {
            let newestMs = state.positionMs + state.behindLiveMs(at: nowMs)
            state.behindLiveMs = newestMs - min(newestMs, positionMs)
        }
        state.positionMs = positionMs
        state.sampledAtMs = nowMs
    }

    public func setRate(_ rate: Double) {
        player.defaultRate = Float(rate)
        if player.timeControlStatus != .paused { player.rate = Float(rate) }
        state.rate = rate
    }

    /// AVPlayer has no speed at which it stands still and still counts as playing, so it pauses here
    /// and `state` says what is meant.
    public func hold(_ held: Bool) {
        guard held != state.isHeld, !state.isAwaitingServer else { return }
        state.isHeld = held
        // On the way to a place it goes on once it is there.
        if held { player.pause() } else if resumeTargetMs != nil { pendingAutoplay = true } else { player.play() }
        tick(player.currentTime())
    }

    /// Whether the picture moves, by the player's own clock: after a seek it says that it plays while it still
    /// decodes its way from the last keyframe, which can take seconds, and only the clock stands still until then.
    private var isRunning: Bool { (player.currentItem?.timebase).map { CMTimebaseGetRate($0) > 0 } ?? false }

    public var reading: PlayerReading {
        let isPaused = !state.isUnderWay
        let time = filmTime(player.currentTime())
        return PlayerReading(
            positionMs: state.isSeeking || !time.isNumeric ? state.positionMs : UInt64(max(0, time.seconds) * 1000),
            durationMs: state.durationMs,
            isLoading: !state.isReadyToPlay || state.isSeeking || state.status == .loading || !(isPaused || state.isHeld || isRunning),
            isPaused: isPaused,
            bufferedMs: (player.currentItem?.loadedTimeRanges ?? []).map(\.timeRangeValue).compactMap { range in
                let start = filmTime(range.start), end = filmTime(range.end)
                guard start.isNumeric, end.isNumeric, end > start, end.seconds > 0 else { return nil }
                return UInt64(max(0, start.seconds) * 1000)...UInt64(end.seconds * 1000)
            }
        )
    }

    public func selectAudioTrack(id: String) {
        guard let item = player.currentItem,
              let group = audibleGroup,
              let index = Self.trackIndex(from: id, prefix: "av-audio-"),
              group.options.indices.contains(index)
        else { return }
        item.select(group.options[index], in: group)
        publishTrackOptions(for: item)
    }

    public func selectSubtitleTrack(id: String?) {
        guard let item = player.currentItem, let group = legibleGroup else { return }
        if let id,
           let index = Self.trackIndex(from: id, prefix: "av-sub-"),
           group.options.indices.contains(index) {
            item.select(group.options[index], in: group)
        } else {
            item.select(nil, in: group)
        }
        publishTrackOptions(for: item)
    }

    public func awaitItem() {
        stop()
        state.status = .loading
    }

    public func stop() {
        loadGeneration &+= 1
        pendingResumeSeekMs = nil
        resumeTargetMs = nil
        seekTargetMs = nil
        pendingAutoplay = false
        isAwaitingDecision = false
        removeObservers()
        #if os(iOS)
        if pipController?.isPictureInPictureActive == true {
            pipController?.stopPictureInPicture()
        }
        let pipPossible = pipController?.isPictureInPicturePossible ?? false
        #else
        let pipPossible = false
        #endif
        player.pause()
        player.defaultRate = 1
        player.replaceCurrentItem(with: nil)
        state = PlaybackState()
        state.isPictureInPicturePossible = pipPossible
    }

    private struct LoadedMediaTracks {
        let audible: AVMediaSelectionGroup?
        let legible: AVMediaSelectionGroup?
        let fallbackAudioTracks: [MediaTrackOption]
    }

    private func refreshMediaTracks() {
        guard let item = player.currentItem else { return }
        tracksTask?.cancel()
        let generation = loadGeneration
        let assetBox = UncheckedSendableBox(value: item.asset)
        tracksTask = Task { [weak self] in
            let groups = await Self.loadMediaGroups(from: assetBox)
            guard !Task.isCancelled, let self, self.loadGeneration == generation, let currentItem = self.player.currentItem else { return }
            self.audibleGroup = groups.value.audible
            self.legibleGroup = groups.value.legible
            self.fallbackAudioTracks = groups.value.fallbackAudioTracks
            self.publishTrackOptions(for: currentItem)
            self.onTracksLoaded?()
        }
    }

    nonisolated private static func loadMediaGroups(
        from assetBox: UncheckedSendableBox<AVAsset>
    ) async -> UncheckedSendableBox<LoadedMediaTracks> {
        let asset = assetBox.value
        let audible = try? await asset.loadMediaSelectionGroup(for: .audible)
        let legible = try? await asset.loadMediaSelectionGroup(for: .legible)
        let fallbackAudioTracks: [MediaTrackOption]
        if audible == nil || audible?.options.isEmpty == true {
            let rawAudioTracks = (try? await asset.loadTracks(withMediaType: .audio)) ?? []
            var snapshots: [RawAudioTrackSnapshot] = []
            snapshots.reserveCapacity(rawAudioTracks.count)
            for track in rawAudioTracks {
                let isPlayable = (try? await track.load(.isPlayable)) ?? true
                guard isPlayable else {
                    snapshots.append(RawAudioTrackSnapshot(isPlayable: false, isEnabled: false))
                    continue
                }
                let isEnabled = (try? await track.load(.isEnabled)) ?? false
                let extendedTag = try? await track.load(.extendedLanguageTag)
                let isoCode = try? await track.load(.languageCode)
                snapshots.append(RawAudioTrackSnapshot(
                    isPlayable: true,
                    isEnabled: isEnabled,
                    extendedLanguageTag: extendedTag,
                    languageCode: isoCode
                ))
            }
            fallbackAudioTracks = MediaTrackDescriptor.fallbackAudioTracks(from: snapshots).map { descriptor in
                MediaTrackOption(
                    id: descriptor.id,
                    index: descriptor.index,
                    displayName: descriptor.displayName,
                    rawDisplayName: descriptor.rawDisplayName,
                    languageCode: descriptor.languageCode,
                    isSelected: true,
                    isForced: descriptor.isForced,
                    isSDH: descriptor.isSDH
                )
            }
        } else {
            fallbackAudioTracks = []
        }
        return UncheckedSendableBox(value: LoadedMediaTracks(
            audible: audible,
            legible: legible,
            fallbackAudioTracks: fallbackAudioTracks
        ))
    }

    private func publishTrackOptions(for item: AVPlayerItem) {
        let selection = item.currentMediaSelection
        if let audibleGroup, !audibleGroup.options.isEmpty {
            let selected = selection.selectedMediaOption(in: audibleGroup)
            let labels = Self.disambiguatedLabels(for: audibleGroup.options)
            state.audioTracks = audibleGroup.options.enumerated().map { index, option in
                MediaTrackOption(
                    id: "av-audio-\(index)",
                    index: index,
                    displayName: labels[index],
                    rawDisplayName: option.displayName,
                    languageCode: option.extendedLanguageTag,
                    isSelected: option == selected,
                    isForced: false,
                    isSDH: option.hasMediaCharacteristic(.describesVideoForAccessibility)
                )
            }
        } else {
            state.audioTracks = fallbackAudioTracks
        }

        if let legibleGroup {
            let selected = selection.selectedMediaOption(in: legibleGroup)
            let labels = Self.disambiguatedLabels(for: legibleGroup.options)
            state.subtitleTracks = legibleGroup.options.enumerated().map { index, option in
                MediaTrackOption(
                    id: "av-sub-\(index)",
                    index: index,
                    displayName: labels[index],
                    rawDisplayName: option.displayName,
                    languageCode: option.extendedLanguageTag,
                    isSelected: option == selected,
                    isForced: option.hasMediaCharacteristic(.containsOnlyForcedSubtitles),
                    isSDH: option.hasMediaCharacteristic(.describesMusicAndSoundForAccessibility)
                        || option.hasMediaCharacteristic(.transcribesSpokenDialogForAccessibility)
                )
            }
        } else {
            state.subtitleTracks = []
        }
    }

    private static func disambiguatedLabels(for options: [AVMediaSelectionOption]) -> [String] {
        var counts: [String: Int] = [:]
        for option in options {
            counts[option.displayName, default: 0] += 1
        }
        var seen: [String: Int] = [:]
        return options.map { option in
            let base = option.displayName
            guard (counts[base] ?? 0) > 1 else { return base }
            var qualifiers: [String] = []
            if option.hasMediaCharacteristic(.containsOnlyForcedSubtitles), !base.localizedCaseInsensitiveContains("forced") {
                qualifiers.append("Forced")
            }
            if (option.hasMediaCharacteristic(.describesMusicAndSoundForAccessibility)
                || option.hasMediaCharacteristic(.transcribesSpokenDialogForAccessibility)),
               !base.localizedCaseInsensitiveContains("sdh") {
                qualifiers.append("SDH")
            }
            if option.hasMediaCharacteristic(.describesVideoForAccessibility),
               !base.localizedCaseInsensitiveContains("audio description") {
                qualifiers.append("Audio Description")
            }
            if option.hasMediaCharacteristic(.isOriginalContent),
               !base.localizedCaseInsensitiveContains("original") {
                qualifiers.append("Original")
            }
            if let qualifier = MediaStream.friendlyLanguageQualifier(for: option.extendedLanguageTag),
               !base.localizedCaseInsensitiveContains(qualifier),
               !qualifiers.contains(where: { $0.localizedCaseInsensitiveContains(qualifier) }) {
                qualifiers.append(qualifier)
            } else if let lang = option.extendedLanguageTag,
                      !lang.isEmpty,
                      !base.localizedCaseInsensitiveContains(lang),
                      qualifiers.isEmpty {
                qualifiers.append(lang)
            }
            let candidate = qualifiers.isEmpty ? base : "\(base) (\(qualifiers.joined(separator: ", ")))"
            let occurrence = (seen[candidate] ?? 0) + 1
            seen[candidate] = occurrence
            return occurrence > 1 ? "\(candidate) #\(occurrence)" : candidate
        }
    }

    private static func trackIndex(from id: String, prefix: String) -> Int? {
        guard id.hasPrefix(prefix) else { return nil }
        return Int(id.dropFirst(prefix.count))
    }

    private func filmTime(_ time: CMTime) -> CMTime {
        guard let clock, time.isNumeric else { return time }
        return time - CMTime(seconds: clock.ahead, preferredTimescale: 1000)
    }

    private func tick(_ playerTime: CMTime) {
        let time = filmTime(playerTime)
        if time.isNumeric, time.seconds.isFinite, time.seconds >= 0 {
            if resumeTargetMs == nil, !state.isSeeking, !state.status.isFailed {
                state.positionMs = UInt64(time.seconds * 1000)
                state.sampledAtMs = PlaybackState.clockMs()
            }
        }
        if clock != nil, state.durationMs != nil {
            // The playlist lists the whole film. AVPlayer makes it longer by what its clock is off.
        } else if let duration = player.currentItem?.duration, duration.isNumeric, duration.seconds.isFinite {
            state.durationMs = UInt64(max(0, duration.seconds) * 1000)
        } else {
            state.durationMs = nil
        }
        if isLive, seekTargetMs == nil, time.isNumeric, let ranges = player.currentItem?.seekableTimeRanges.map(\.timeRangeValue),
           let oldest = ranges.first?.start, let newest = ranges.last?.end, oldest.isNumeric, newest.isNumeric {
            state.behindLiveMs = UInt64(max(0, newest.seconds - time.seconds) * 1000)
            state.liveReach.oldestMs = UInt64(max(0, oldest.seconds) * 1000)
            if player.timeControlStatus == .playing { state.liveReach.played(behindMs: state.behindLiveMs) }
        }
        if player.rate > 0 {
            state.rate = Double(player.rate)
        }
        updateVideoAspectRatio()
        let buffering = isBuffering()
        if state.isBuffering != buffering { state.isBuffering = buffering }
        switch state.status {
        case .ended, .failed: return
        case .idle, .loading, .playing, .paused: break
        }
        // A channel's failure arrives through its status, which may open it again.
        if !isLive, let error = player.currentItem?.error {
            return lose(state.isReadyToPlay ? .brokeOff : .neverOpened, .stopped(by: error))
        }
        if resumeTargetMs != nil {
            state.status = pendingAutoplay ? .loading : .paused
            return
        }
        switch player.timeControlStatus {
        case .playing: state.status = .playing
        case .paused: state.status = state.isHeld ? .playing : .paused
        case .waitingToPlayAtSpecifiedRate: state.status = .loading
        @unknown default: state.status = .loading
        }
    }

    /// Stalled for media data: a pending resume seek, AVPlayer waiting to play, or a picture that does not
    /// move over a buffer that is neither likely to keep up nor full. One that moves plays what is loaded,
    /// also when no more comes.
    private func isBuffering() -> Bool {
        guard let item = player.currentItem else { return false }
        if resumeTargetMs != nil { return true }
        if player.timeControlStatus == .waitingToPlayAtSpecifiedRate { return true }
        return !isRunning && !item.isPlaybackLikelyToKeepUp && !item.isPlaybackBufferFull
    }

    private func updateVideoAspectRatio() {
        guard let size = player.currentItem?.presentationSize, size.width > 0, size.height > 0 else { return }
        let ratio = Double(size.width / size.height)
        if state.videoAspectRatio != ratio {
            state.videoAspectRatio = ratio
        }
    }

    private func activateAudioSession(isAudio: Bool) {
        let session = AVAudioSession.sharedInstance()
        do {
            #if os(tvOS)
            let policy: AVAudioSession.RouteSharingPolicy = isAudio ? .longFormAudio : .default
            #else
            let policy: AVAudioSession.RouteSharingPolicy = isAudio ? .longFormAudio : .longFormVideo
            #endif
            try session.setCategory(.playback, mode: isAudio ? .default : .moviePlayback, policy: policy, options: [])
            try session.setActive(true)
        } catch {
            // Playback still works in the foreground; background audio and AirPlay routing may not.
            Self.log.error("Audio session activation failed: \(error.localizedDescription, privacy: .public)")
        }
    }

    /// Applies crisp, portrait-legible styling to native `mov_text` / WebVTT subtitles
    /// without overriding the user's system accessibility caption palette.
    private static func makeNativeSubtitleStyleRule() -> AVTextStyleRule? {
        AVTextStyleRule(textMarkupAttributes: [
            kCMTextMarkupAttribute_RelativeFontSize as String: 165,
            kCMTextMarkupAttribute_CharacterEdgeStyle as String: kCMTextMarkupCharacterEdgeStyle_DropShadow as String,
            kCMTextMarkupAttribute_GenericFontFamilyName as String: kCMTextMarkupGenericFontName_SansSerif as String,
        ])
    }

    /// File-backed assets expose HDR tracks up front; HLS transcodes are delivered as SDR by PMS.
    nonisolated private static func containsHDR(_ url: URL) async -> Bool {
        let asset = AVURLAsset(url: url)
        guard let tracks = try? await asset.loadTracks(withMediaCharacteristic: .containsHDRVideo) else { return false }
        return !tracks.isEmpty
    }
}

/// Transfers thread-safe AVFoundation references loaded asynchronously back to the main actor.
private struct UncheckedSendableBox<Value>: @unchecked Sendable {
    let value: Value
}
#endif
