import Foundation

/// Snapshot of visible track and quality state bound to the player UI and pickers.
public struct PlayerVisibleTrackState: Sendable, Equatable {
    public var selectedAudioID: Int?
    public var selectedSubtitleID: Int?
    public var isBurningSubtitles: Bool
    public var subtitleDeliveryMode: SubtitleDeliveryMode?
    public var forceHLSAudioRemux: Bool
    public var quality: PlaybackQuality
    public var pendingQuality: PlaybackQuality?

    public init(
        selectedAudioID: Int? = nil,
        selectedSubtitleID: Int? = nil,
        isBurningSubtitles: Bool = false,
        subtitleDeliveryMode: SubtitleDeliveryMode? = nil,
        forceHLSAudioRemux: Bool = false,
        quality: PlaybackQuality = .original,
        pendingQuality: PlaybackQuality? = nil
    ) {
        self.selectedAudioID = selectedAudioID
        self.selectedSubtitleID = selectedSubtitleID
        self.isBurningSubtitles = isBurningSubtitles
        self.subtitleDeliveryMode = subtitleDeliveryMode
        self.forceHLSAudioRemux = forceHLSAudioRemux
        self.quality = quality
        self.pendingQuality = pendingQuality
    }

    public init(
        trackState: TrackSwitchState,
        quality: PlaybackQuality,
        pendingQuality: PlaybackQuality?
    ) {
        self.init(
            selectedAudioID: trackState.selectedAudioID,
            selectedSubtitleID: trackState.selectedSubtitleID,
            isBurningSubtitles: trackState.isBurningSubtitles,
            subtitleDeliveryMode: trackState.subtitleDeliveryMode,
            forceHLSAudioRemux: trackState.forceHLSAudioRemux,
            quality: quality,
            pendingQuality: pendingQuality
        )
    }
}

/// Non-fatal notice emitted when a track switch or barrier reconciliation fails while playback is preserved.
public struct PlayerTrackNotice: Sendable, Equatable {
    public let error: PlexError
    public let key: String
    public let userMessage: String
    public let restoreError: PlexError?
    public let partID: Int?

    public init(
        error: PlexError,
        key: String,
        userMessage: String,
        restoreError: PlexError? = nil,
        partID: Int? = nil
    ) {
        self.error = error
        self.key = key
        self.userMessage = userMessage
        self.restoreError = restoreError
        self.partID = partID
    }
}

/// Single source of truth for visible player track selection, quality barriers, subtitle burn fallback,
/// and PMS stream serialization.
///
/// Visible picker state (`selectedAudioID`, `selectedSubtitleID`, `isBurningSubtitles`,
/// `subtitleDeliveryMode`, `forceHLSAudioRemux`) is derived directly from `TrackSwitchCoordinator.activeState`
/// and pushed to observers on every synchronous and asynchronous transition, making stale optimistic
/// picker state unrepresentable when a barrier supersedes an in-flight switch or fails reconciliation.
@MainActor
public final class PlayerTrackSession: Sendable {
    private let coordinator: TrackSwitchCoordinator
    private var subtitleFallback: DirectPlaySubtitleFallback
    private var pendingQualityState: (quality: PlaybackQuality, token: UInt64, generation: UInt64)?
    private var nextPendingQualityToken: UInt64 = 0

    public private(set) var quality: PlaybackQuality
    public private(set) var loadedQuality: PlaybackQuality
    /// The quality picked for streams, set aside while a downloaded file plays at its own.
    private var streamQuality: PlaybackQuality?
    public private(set) var lastNotice: PlayerTrackNotice?

    public var onVisibleStateChanged: (@MainActor (PlayerVisibleTrackState) -> Void)?
    public var onNotice: (@MainActor (PlayerTrackNotice) -> Void)?

    public init(
        initialState: TrackSwitchState = TrackSwitchState(),
        quality: PlaybackQuality = .original
    ) {
        self.coordinator = TrackSwitchCoordinator(initialState: initialState)
        self.subtitleFallback = DirectPlaySubtitleFallback()
        self.quality = quality
        self.loadedQuality = quality
    }

    public var generation: UInt64 { coordinator.generation }
    public var committedState: TrackSwitchState { coordinator.committedState }
    public var activeState: TrackSwitchState { coordinator.activeState }
    public var serverPersistence: ServerPersistence { coordinator.serverPersistence }
    public var persistedSelection: TrackStreamSelection? { coordinator.persistedSelection }

    public var selectedAudioID: Int? { coordinator.activeState.selectedAudioID }
    public var selectedSubtitleID: Int? { coordinator.activeState.selectedSubtitleID }
    public var isBurningSubtitles: Bool { coordinator.activeState.isBurningSubtitles }
    public var subtitleDeliveryMode: SubtitleDeliveryMode? { coordinator.activeState.subtitleDeliveryMode }
    public var forceHLSAudioRemux: Bool { coordinator.activeState.forceHLSAudioRemux }
    public var unmatchedAudioIDs: Set<Int> { subtitleFallback.unmatchedAudioIDs }
    public var attemptedAudioFallbackIDs: Set<Int> { subtitleFallback.attemptedAudioFallbackIDs }

    public var pendingQuality: PlaybackQuality? {
        guard let pending = pendingQualityState,
              pending.generation == coordinator.generation
        else { return nil }
        return pending.quality
    }

    public var visibleState: PlayerVisibleTrackState {
        PlayerVisibleTrackState(
            trackState: coordinator.activeState,
            quality: quality,
            pendingQuality: pendingQuality
        )
    }

    /// Resets per-item track, subtitle fallback, and pending-quality state while preserving the user's `quality` preference.
    public func reset(to state: TrackSwitchState = TrackSwitchState()) {
        subtitleFallback.reset()
        pendingQualityState = nil
        if let streamQuality { quality = streamQuality }
        streamQuality = nil
        coordinator.reset(to: state)
        notifyVisibleStateChanged(applying: state)
    }

    /// Resets per-item track state from `item` when starting a fresh playback load.
    public func resetForItem(
        _ item: MediaItem,
        selectedSubtitle: MediaStream? = nil,
        isLocalFile: Bool = false,
        hasActiveTranscodeSession: Bool = false,
        onServer: StreamChoice? = nil
    ) {
        subtitleFallback.reset()
        pendingQualityState = nil
        if isLocalFile, quality != .original {
            streamQuality = quality
            quality = .original
        }
        let audioID = MediaStream.effectiveAudio(in: item.audioStreams)?.id
        let subtitleID = item.subtitleStreams.first(where: \.selected)?.id
        var next = TrackSwitchState(
            selectedAudioID: audioID,
            selectedSubtitleID: subtitleID
        )
        if !isLocalFile, item.playable == .video {
            let subtitle = selectedSubtitle ?? item.subtitleStreams.first(where: \.selected)
            let mode = subtitleFallback.effectiveSubtitleMode(
                for: subtitle,
                quality: quality,
                forceHLSAudioRemux: false,
                forceTranscode: hasActiveTranscodeSession && !quality.forceTranscode,
                nativeTrackMatchedOverride: true
            )
            next.subtitleDeliveryMode = mode
            next.isBurningSubtitles = (mode == .burn)
        }
        // `0` is Plex's word for no subtitles.
        coordinator.reset(to: next, server: onServer.map { TrackStreamSelection(audioStreamID: $0.audioID, subtitleStreamID: $0.subtitleID ?? 0) })
        notifyVisibleStateChanged(applying: next)
    }

    /// Whether a downloaded title plays from its file rather than its server.
    /// - Parameter isReload: The title was already playing, and the viewer changed its tracks or quality.
    public func playsDownloadedFile(isReload: Bool, hasServer: Bool) -> Bool {
        if !hasServer || !isReload { return true }
        return !isBurningSubtitles && subtitleDeliveryMode == nil && !forceHLSAudioRemux && !quality.forceTranscode
    }

    /// Records the quality level actually loaded into the playback engine.
    public func markLoaded(quality: PlaybackQuality) {
        loadedQuality = quality
    }

    /// Marks the start of a new asset load for the current item, preserving remembered unmatched subtitle IDs.
    public func beginLoad() {
        subtitleFallback.beginLoad()
    }

    /// Marks that native player tracks have finished loading for the current asset load.
    public func markTracksLoaded() {
        subtitleFallback.markTracksLoaded()
    }

    /// Syncs committed/active Plex stream IDs when item metadata finishes enriching without an intervening switch.
    @discardableResult
    public func syncMetadataStreamsIfUnchanged(from item: MediaItem, expectedGeneration: UInt64) -> Bool {
        guard coordinator.generation == expectedGeneration else { return false }
        let audioID = MediaStream.effectiveAudio(in: item.audioStreams)?.id
        let subtitleID = item.subtitleStreams.first(where: \.selected)?.id
        coordinator.syncCommitted(audioID: audioID, subtitleID: subtitleID)
        notifyVisibleStateChanged()
        return true
    }

    /// Keeps subtitle delivery flags aligned when an incompatible container forces transcoding on `.original` quality.
    public func syncForcedTranscodeSubtitleDelivery(for selectedSubtitle: MediaStream?) {
        let nativeMatched = selectedSubtitle.map { subtitleFallback.isNativeTrackMatched(for: $0.id) } ?? true
        let mode = subtitleFallback.effectiveSubtitleMode(
            for: selectedSubtitle,
            quality: quality,
            forceHLSAudioRemux: forceHLSAudioRemux,
            forceTranscode: true,
            nativeTrackMatchedOverride: nativeMatched && !isBurningSubtitles
        )
        if subtitleDeliveryMode != mode || isBurningSubtitles != (mode == .burn) {
            coordinator.syncSubtitleDelivery(isBurning: mode == .burn, mode: mode)
            notifyVisibleStateChanged()
        }
    }

    /// Evaluates loaded native audio tracks against the active Plex audio selection.
    public func evaluateAudioTracks(
        plexAudioStreams: [MediaStream],
        nativeAudioTracks: [MediaTrackDescriptor],
        selectedNativeAudioIDs: Set<String>,
        hasActiveTranscodeSession: Bool,
        isLocalFile: Bool = false,
        canTriggerAudioRemuxFallback: Bool
    ) -> DirectPlayAudioAction {
        subtitleFallback.evaluateAudioTracks(
            selectedAudioID: selectedAudioID,
            plexAudioStreams: plexAudioStreams,
            nativeAudioTracks: nativeAudioTracks,
            selectedNativeAudioIDs: selectedNativeAudioIDs,
            forceHLSAudioRemux: forceHLSAudioRemux,
            quality: quality,
            hasActiveTranscodeSession: hasActiveTranscodeSession,
            isLocalFile: isLocalFile,
            canTriggerAudioRemuxFallback: canTriggerAudioRemuxFallback
        )
    }

    /// Surfaces a non-fatal notice when the selected audio track cannot play natively
    /// and server-side HLS audio remux is unavailable (for example offline or local-file playback).
    public func reportUnavailableNativeAudio(for item: MediaItem, audioID: Int, streamLabel: String) {
        emitNotice(PlayerTrackNotice(
            error: .playbackUnsupported(
                ratingKey: item.ratingKey,
                title: item.title,
                reason: "audio track \"\(streamLabel)\" is not available natively"
            ),
            key: "audio-unavailable-\(item.ratingKey)-\(audioID)-\(coordinator.generation)",
            userMessage: "Selected audio track \"\(streamLabel)\" is not available natively on this device and cannot be remuxed right now. Playback continues with the available audio track."
        ))
    }

    /// Evaluates loaded native subtitle tracks against the active Plex subtitle selection.
    public func evaluateSubtitleTracks(
        plexSubtitleStreams: [MediaStream],
        nativeSubtitleTracks: [MediaTrackDescriptor],
        selectedNativeSubtitleIDs: Set<String>,
        hasActiveTranscodeSession: Bool,
        canTriggerBurnFallback: Bool
    ) -> DirectPlaySubtitleAction {
        subtitleFallback.evaluateSubtitleTracks(
            selectedSubtitleID: selectedSubtitleID,
            plexSubtitleStreams: plexSubtitleStreams,
            nativeSubtitleTracks: nativeSubtitleTracks,
            selectedNativeSubtitleIDs: selectedNativeSubtitleIDs,
            isBurningSubtitles: isBurningSubtitles,
            subtitleDeliveryMode: subtitleDeliveryMode,
            quality: quality,
            forceHLSAudioRemux: forceHLSAudioRemux,
            hasActiveTranscodeSession: hasActiveTranscodeSession,
            canTriggerBurnFallback: canTriggerBurnFallback
        )
    }

    /// Switches playback quality via a serialized barrier behind any in-flight `PUT /library/parts/{id}`.
    /// Rolls visible track selection back to `committedState` if an in-flight track switch was superseded,
    /// and preserves existing playback and `quality` when PMS reconciliation fails.
    @discardableResult
    public func setQuality(
        _ next: PlaybackQuality,
        for item: MediaItem?,
        isVideoPresentation: Bool,
        serverName: String?,
        activeItem: @escaping @MainActor () -> MediaItem? = { nil },
        isContextValid: @escaping @MainActor () -> Bool = { true },
        reconcilePersist: (@Sendable (TrackStreamSelection) async throws(PlexError) -> Void)? = nil,
        readLiveSnapshot: @escaping @MainActor () -> LivePlaybackSnapshot,
        onReload: @escaping @MainActor (TrackSwitchState, LivePlaybackSnapshot) -> Void = { _, _ in }
    ) -> Task<TrackSwitchBarrierOutcome, Never>? {
        guard next != (pendingQuality ?? quality) else { return nil }
        if next == quality, pendingQuality != nil {
            pendingQualityState = nil
            coordinator.supersedePending()
            notifyVisibleStateChanged()
            return nil
        }
        guard let serverName,
              let item,
              isVideoPresentation,
              item.playable != .live
        else {
            pendingQualityState = nil
            quality = next
            streamQuality = nil
            notifyVisibleStateChanged()
            return nil
        }

        let ratingKey = item.ratingKey
        let targetQuality = next
        nextPendingQualityToken &+= 1
        let token = nextPendingQualityToken

        let task = coordinator.enqueueBarrier(
            transformState: { [weak self] committed in
                guard let self else { return committed }
                let currentItem = activeItem() ?? item
                return self.subtitleFallback.reconciledTrackState(committed, for: currentItem, quality: targetQuality)
            },
            isContextValid: { [weak self] in
                guard let self else { return false }
                return self.pendingQualityState?.token == token && isContextValid()
            },
            reconcilePersist: reconcilePersist,
            readLiveSnapshot: readLiveSnapshot,
            onComplete: { [weak self] outcome in
                guard let self else { return }
                if self.pendingQualityState?.token == token {
                    self.pendingQualityState = nil
                }
                switch outcome {
                case let .executed(state, snapshot):
                    self.quality = targetQuality
                    self.streamQuality = nil
                    self.notifyVisibleStateChanged(applying: state)
                    onReload(state, snapshot)
                case let .reconciliationFailed(rolledBackTo, error):
                    self.notifyVisibleStateChanged(applying: rolledBackTo)
                    self.emitNotice(PlayerTrackNotice(
                        error: error,
                        key: "streams-reconcile-quality-\(ratingKey)-\(self.coordinator.generation)",
                        userMessage: "Could not sync track selection with \(serverName). Quality stayed at \(self.quality.shortLabel); try again."
                    ))
                case .superseded:
                    self.notifyVisibleStateChanged()
                }
            }
        )
        pendingQualityState = (quality: targetQuality, token: token, generation: coordinator.generation)
        notifyVisibleStateChanged()
        return task
    }

    /// Retries loading the active item behind any in-flight `PUT /library/parts/{id}` barrier.
    @discardableResult
    public func retryCurrent(
        for item: MediaItem,
        serverName: String?,
        hasMatchingServer: @escaping @MainActor () -> Bool = { true },
        activeItem: @escaping @MainActor () -> MediaItem? = { nil },
        isContextValid: @escaping @MainActor () -> Bool = { true },
        reconcilePersist: (@Sendable (TrackStreamSelection) async throws(PlexError) -> Void)? = nil,
        readLiveSnapshot: @escaping @MainActor () -> LivePlaybackSnapshot,
        onReload: @escaping @MainActor (TrackSwitchState, LivePlaybackSnapshot) -> Void = { _, _ in }
    ) -> Task<TrackSwitchBarrierOutcome, Never> {
        let ratingKey = item.ratingKey
        let serverLabel = serverName ?? "Plex Media Server"

        let task = coordinator.enqueueBarrier(
            transformState: { [weak self] committed in
                guard let self, hasMatchingServer() else { return committed }
                let currentItem = activeItem() ?? item
                return self.subtitleFallback.reconciledTrackState(committed, for: currentItem, quality: self.quality)
            },
            isContextValid: isContextValid,
            reconcilePersist: reconcilePersist,
            readLiveSnapshot: readLiveSnapshot,
            onComplete: { [weak self] outcome in
                guard let self else { return }
                switch outcome {
                case let .executed(state, snapshot):
                    self.notifyVisibleStateChanged(applying: state)
                    onReload(state, snapshot)
                case let .reconciliationFailed(rolledBackTo, error):
                    self.notifyVisibleStateChanged(applying: rolledBackTo)
                    self.emitNotice(PlayerTrackNotice(
                        error: error,
                        key: "streams-reconcile-retry-\(ratingKey)-\(self.coordinator.generation)",
                        userMessage: "Could not sync track selection with \(serverLabel). Existing playback was kept; try again."
                    ))
                case .superseded:
                    break
                }
            }
        )
        notifyVisibleStateChanged()
        return task
    }

    /// Upgrades an unmatched Direct Play embedded subtitle to server burn-in behind a serialized barrier.
    @discardableResult
    public func triggerOneShotBurnFallback(
        for item: MediaItem,
        subtitleID: Int,
        serverName: String,
        isContextValid: @escaping @MainActor () -> Bool = { true },
        reconcilePersist: (@Sendable (TrackStreamSelection) async throws(PlexError) -> Void)? = nil,
        readLiveSnapshot: @escaping @MainActor () -> LivePlaybackSnapshot,
        onReload: @escaping @MainActor (TrackSwitchState, LivePlaybackSnapshot) -> Void = { _, _ in }
    ) -> Task<TrackSwitchBarrierOutcome, Never> {
        let ratingKey = item.ratingKey

        let task = coordinator.enqueueBarrier(
            transformState: { committed in
                DirectPlaySubtitleFallback.applyBurnFallback(to: committed, subtitleID: subtitleID)
            },
            isContextValid: { [weak self] in
                guard let self else { return false }
                return isContextValid()
                    && self.coordinator.committedState.selectedSubtitleID == subtitleID
                    && !self.coordinator.committedState.isBurningSubtitles
            },
            reconcilePersist: reconcilePersist,
            readLiveSnapshot: readLiveSnapshot,
            onComplete: { [weak self] outcome in
                guard let self else { return }
                switch outcome {
                case let .executed(state, snapshot):
                    self.notifyVisibleStateChanged(applying: state)
                    onReload(state, snapshot)
                case let .reconciliationFailed(rolledBackTo, error):
                    self.notifyVisibleStateChanged(applying: rolledBackTo)
                    self.emitNotice(PlayerTrackNotice(
                        error: error,
                        key: "streams-reconcile-burn-\(ratingKey)-\(self.coordinator.generation)",
                        userMessage: "Could not sync track selection with \(serverName) before enabling burned subtitles. Existing playback was kept; retry track selection or playback."
                    ))
                case .superseded:
                    break
                }
            }
        )
        notifyVisibleStateChanged()
        return task
    }

    /// Upgrades an unmatched Direct Play audio stream to server HLS audio remux behind a serialized barrier.
    @discardableResult
    public func triggerOneShotAudioRemuxFallback(
        for item: MediaItem,
        audioID: Int,
        serverName: String,
        activeItem: @escaping @MainActor () -> MediaItem? = { nil },
        isContextValid: @escaping @MainActor () -> Bool = { true },
        reconcilePersist: (@Sendable (TrackStreamSelection) async throws(PlexError) -> Void)? = nil,
        readLiveSnapshot: @escaping @MainActor () -> LivePlaybackSnapshot,
        onReload: @escaping @MainActor (TrackSwitchState, LivePlaybackSnapshot) -> Void = { _, _ in },
        onReconciliationFailed: @escaping @MainActor (UInt64) -> Void = { _ in }
    ) -> Task<TrackSwitchBarrierOutcome, Never> {
        let ratingKey = item.ratingKey
        let streamLabel = item.audioStreams.first(where: { $0.id == audioID })?.label ?? "Audio track \(audioID)"

        let task = coordinator.enqueueBarrier(
            transformState: { [weak self] committed in
                guard let self else { return committed }
                let currentItem = activeItem() ?? item
                return self.subtitleFallback.applyAudioRemuxFallback(
                    to: committed,
                    audioID: audioID,
                    for: currentItem,
                    quality: self.quality
                )
            },
            isContextValid: { [weak self] in
                guard let self else { return false }
                return isContextValid()
                    && self.coordinator.committedState.selectedAudioID == audioID
                    && !self.coordinator.committedState.forceHLSAudioRemux
            },
            reconcilePersist: reconcilePersist,
            readLiveSnapshot: readLiveSnapshot,
            onComplete: { [weak self] outcome in
                guard let self else { return }
                switch outcome {
                case let .executed(state, snapshot):
                    self.notifyVisibleStateChanged(applying: state)
                    onReload(state, snapshot)
                case let .reconciliationFailed(rolledBackTo, error):
                    let barrierGeneration = self.coordinator.generation
                    self.notifyVisibleStateChanged(applying: rolledBackTo)
                    self.emitNotice(PlayerTrackNotice(
                        error: error,
                        key: "streams-reconcile-audio-remux-\(ratingKey)-\(barrierGeneration)",
                        userMessage: "Selected audio track \"\(streamLabel)\" is not available natively and could not be synced with \(serverName) for remux. Existing playback was kept; retry track selection or playback."
                    ))
                    guard self.coordinator.generation == barrierGeneration else { return }
                    onReconciliationFailed(barrierGeneration)
                case .superseded:
                    break
                }
            }
        )
        notifyVisibleStateChanged()
        return task
    }

    /// Persists a Plex audio stream selection (or commits locally when offline) and updates visible picker state.
    @discardableResult
    public func selectAudioStream(
        _ streamID: Int,
        in item: MediaItem,
        nativeAudioTracks: [MediaTrackDescriptor],
        nativeSubtitleTracks: [MediaTrackDescriptor],
        serverName: String?,
        partID: Int?,
        decoder: DecoderProfile = .avFoundation,
        isTranscoding: @escaping @MainActor () -> Bool = { false },
        isContextValid: @escaping @MainActor () -> Bool = { true },
        persist: (@Sendable (TrackStreamSelection) async throws(PlexError) -> Void)? = nil,
        readLiveSnapshot: @escaping @MainActor () -> LivePlaybackSnapshot,
        onLocalAudioSelect: (@MainActor (String) -> Void)? = nil,
        onCommitted: @escaping @MainActor (TrackSwitchState) -> Void = { _ in },
        onReload: @escaping @MainActor (TrackSwitchState, LivePlaybackSnapshot) -> Void = { _, _ in }
    ) -> Task<TrackSwitchOutcome, Never>? {
        let stream = item.audioStreams.first(where: { $0.id == streamID })
        let matchedAVTrack = stream.flatMap {
            MediaStreamMatcher.match(stream: $0, in: nativeAudioTracks, plexStreams: item.audioStreams)
        }
        let codecSupported: Bool = if let codec = stream?.codec {
            decoder.supportsAudioCodec(codec)
        } else {
            true
        }
        let currentlyTranscoding = isTranscoding()
        let isDirectPlayOriginal = !currentlyTranscoding && quality == .original && !forceHLSAudioRemux
        let requiresAudioRemux: Bool
        if !codecSupported {
            requiresAudioRemux = true
        } else if currentlyTranscoding || forceHLSAudioRemux {
            // While transcoding/remuxing, AVPlayer only exposes the single HLS audio track,
            // not the source file's tracks. Keep remux forced only when this stream was
            // already proven unmatched on Direct Play.
            requiresAudioRemux = !subtitleFallback.isNativeAudioMatched(for: streamID)
        } else {
            let nativeMatched = subtitleFallback.observeManualAudioSelection(
                audioID: streamID,
                matchedNativeTrack: matchedAVTrack != nil,
                isDirectPlayOriginal: isDirectPlayOriginal
            )
            requiresAudioRemux = !nativeMatched
        }

        var proposed = coordinator.activeState
        proposed.selectedAudioID = streamID
        proposed.forceHLSAudioRemux = requiresAudioRemux

        guard let serverName, let partID, let persist else {
            if let matchedAVTrack, codecSupported {
                proposed.forceHLSAudioRemux = false
                coordinator.commitLocal(proposed)
                notifyVisibleStateChanged(applying: proposed)
                onLocalAudioSelect?(matchedAVTrack.id)
            } else {
                let label = stream?.label ?? "Audio track \(streamID)"
                reportUnavailableNativeAudio(for: item, audioID: streamID, streamLabel: label)
            }
            return nil
        }

        if let subID = proposed.selectedSubtitleID,
           let subtitleStream = item.subtitleStreams.first(where: { $0.id == subID }) {
            let nativeSubMatched: Bool = if currentlyTranscoding || forceHLSAudioRemux {
                subtitleFallback.isNativeTrackMatched(for: subID)
            } else {
                subtitleFallback.isNativeTrackMatched(for: subID)
                    && (!proposed.isBurningSubtitles
                        || MediaStreamMatcher.match(
                            stream: subtitleStream,
                            in: nativeSubtitleTracks,
                            plexStreams: item.subtitleStreams
                        ) != nil)
            }
            let mode = subtitleFallback.effectiveSubtitleMode(
                for: subtitleStream,
                quality: quality,
                forceHLSAudioRemux: proposed.forceHLSAudioRemux,
                nativeTrackMatchedOverride: nativeSubMatched
            )
            proposed.subtitleDeliveryMode = mode
            proposed.isBurningSubtitles = (mode == .burn)
        }

        return submitTrackSwitch(
            partID: partID,
            selection: proposed.streamSelection,
            proposedState: proposed,
            noticeKeyPrefix: "streams-audio",
            failureMessage: "Could not switch audio track on \(serverName). Current audio keeps playing; try again.",
            isTranscoding: isTranscoding,
            isContextValid: isContextValid,
            persist: persist,
            readLiveSnapshot: readLiveSnapshot,
            onCommitted: onCommitted,
            onReload: onReload
        )
    }

    /// Persists a Plex subtitle stream selection (`nil` = Off) or commits locally when offline,
    /// keeping visible picker state synchronized across optimistic submission, rollback, and reload.
    @discardableResult
    public func selectSubtitleStream(
        _ streamID: Int?,
        in item: MediaItem,
        nativeSubtitleTracks: [MediaTrackDescriptor],
        serverName: String?,
        partID: Int?,
        isTranscoding: @escaping @MainActor () -> Bool = { false },
        isContextValid: @escaping @MainActor () -> Bool = { true },
        persist: (@Sendable (TrackStreamSelection) async throws(PlexError) -> Void)? = nil,
        readLiveSnapshot: @escaping @MainActor () -> LivePlaybackSnapshot,
        onLocalSubtitleSelect: (@MainActor (String?) -> Void)? = nil,
        onCommitted: @escaping @MainActor (TrackSwitchState) -> Void = { _ in },
        onReload: @escaping @MainActor (TrackSwitchState, LivePlaybackSnapshot) -> Void = { _, _ in }
    ) -> Task<TrackSwitchOutcome, Never>? {
        var proposed = coordinator.activeState

        guard let streamID, let stream = item.subtitleStreams.first(where: { $0.id == streamID }) else {
            proposed.selectedSubtitleID = nil
            proposed.isBurningSubtitles = false
            proposed.subtitleDeliveryMode = nil

            guard let serverName, let partID, let persist else {
                coordinator.commitLocal(proposed)
                notifyVisibleStateChanged(applying: proposed)
                onLocalSubtitleSelect?(nil)
                return nil
            }

            return submitTrackSwitch(
                partID: partID,
                selection: proposed.streamSelection,
                proposedState: proposed,
                noticeKeyPrefix: "streams-sub",
                failureMessage: "Could not turn off subtitles on \(serverName). Current subtitles keep playing; try again.",
                isTranscoding: isTranscoding,
                isContextValid: isContextValid,
                persist: persist,
                readLiveSnapshot: readLiveSnapshot,
                onCommitted: onCommitted,
                onReload: onReload
            )
        }

        if stream.isSidecarTextSubtitle, stream.key != nil {
            guard let serverName, let partID, let persist else { return nil }
            proposed.selectedSubtitleID = streamID
            proposed.isBurningSubtitles = false
            proposed.subtitleDeliveryMode = nil

            return submitTrackSwitch(
                partID: partID,
                selection: proposed.streamSelection,
                proposedState: proposed,
                noticeKeyPrefix: "streams-sub",
                failureMessage: "Could not switch subtitles on \(serverName). Current subtitles keep playing; try again.",
                isTranscoding: isTranscoding,
                isContextValid: isContextValid,
                persist: persist,
                readLiveSnapshot: readLiveSnapshot,
                onCommitted: onCommitted,
                onReload: onReload
            )
        }

        if stream.isImageSubtitle {
            guard let serverName, let partID, let persist else { return nil }
            proposed.selectedSubtitleID = streamID
            proposed.isBurningSubtitles = true
            proposed.subtitleDeliveryMode = .burn

            return submitTrackSwitch(
                partID: partID,
                selection: proposed.streamSelection,
                proposedState: proposed,
                noticeKeyPrefix: "streams-sub",
                failureMessage: "Could not switch subtitles on \(serverName). Current subtitles keep playing; try again.",
                isTranscoding: isTranscoding,
                isContextValid: isContextValid,
                persist: persist,
                readLiveSnapshot: readLiveSnapshot,
                onCommitted: onCommitted,
                onReload: onReload
            )
        }

        let matchedAV = MediaStreamMatcher.match(
            stream: stream,
            in: nativeSubtitleTracks,
            plexStreams: item.subtitleStreams
        )
        let isDirectPlayOriginal = !isTranscoding() && quality == .original && !forceHLSAudioRemux
        let nativeTrackMatched = subtitleFallback.observeManualSelection(
            subtitleID: streamID,
            matchedNativeTrack: matchedAV != nil,
            isDirectPlayOriginal: isDirectPlayOriginal,
            isBurningSubtitles: isBurningSubtitles
        )
        guard let serverName, let partID, let persist else {
            if let matchedAV {
                proposed.selectedSubtitleID = streamID
                proposed.isBurningSubtitles = false
                proposed.subtitleDeliveryMode = nil
                coordinator.commitLocal(proposed)
                notifyVisibleStateChanged(applying: proposed)
                onLocalSubtitleSelect?(matchedAV.id)
            }
            return nil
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

        return submitTrackSwitch(
            partID: partID,
            selection: proposed.streamSelection,
            proposedState: proposed,
            noticeKeyPrefix: "streams-sub",
            failureMessage: "Could not switch subtitles on \(serverName). Current subtitles keep playing; try again.",
            isTranscoding: isTranscoding,
            isContextValid: isContextValid,
            persist: persist,
            readLiveSnapshot: readLiveSnapshot,
            onCommitted: onCommitted,
            onReload: onReload
        )
    }

    private func submitTrackSwitch(
        partID: Int,
        selection: TrackStreamSelection,
        proposedState: TrackSwitchState,
        noticeKeyPrefix: String,
        failureMessage: String,
        isTranscoding: @escaping @MainActor () -> Bool,
        isContextValid: @escaping @MainActor () -> Bool,
        persist: @escaping @Sendable (TrackStreamSelection) async throws(PlexError) -> Void,
        readLiveSnapshot: @escaping @MainActor () -> LivePlaybackSnapshot,
        onCommitted: @escaping @MainActor (TrackSwitchState) -> Void,
        onReload: @escaping @MainActor (TrackSwitchState, LivePlaybackSnapshot) -> Void
    ) -> Task<TrackSwitchOutcome, Never> {
        let task = coordinator.submit(
            selection: selection,
            proposedState: proposedState,
            isTranscoding: isTranscoding,
            forceReload: { [weak self] in
                guard let self else { return false }
                return self.quality != self.loadedQuality
            },
            isContextValid: isContextValid,
            persist: persist,
            readLiveSnapshot: readLiveSnapshot,
            onComplete: { [weak self] outcome in
                guard let self else { return }
                switch outcome {
                case let .committed(state):
                    self.notifyVisibleStateChanged(applying: state)
                    onCommitted(state)
                case let .reloadRequired(state, snapshot):
                    self.notifyVisibleStateChanged(applying: state)
                    onReload(state, snapshot)
                case let .failed(rolledBackTo, error, restoreError):
                    self.notifyVisibleStateChanged(applying: rolledBackTo)
                    if let restoreError {
                        let primaryError: PlexError = if case .cancelled = error { restoreError } else { error }
                        self.emitNotice(PlayerTrackNotice(
                            error: primaryError,
                            key: "\(noticeKeyPrefix)-\(partID)-\(self.coordinator.generation)",
                            userMessage: "\(failureMessage) Server track selection also needs to resync; retry your track selection or reload playback.",
                            restoreError: restoreError,
                            partID: partID
                        ))
                    } else {
                        self.emitNotice(PlayerTrackNotice(
                            error: error,
                            key: "\(noticeKeyPrefix)-\(partID)-\(self.coordinator.generation)",
                            userMessage: failureMessage,
                            partID: partID
                        ))
                    }
                case .superseded:
                    break
                }
            }
        )
        notifyVisibleStateChanged(applying: proposedState)
        return task
    }

    private func notifyVisibleStateChanged(applying state: TrackSwitchState? = nil) {
        let visible = PlayerVisibleTrackState(
            trackState: state ?? coordinator.activeState,
            quality: quality,
            pendingQuality: pendingQuality
        )
        onVisibleStateChanged?(visible)
    }

    private func emitNotice(_ notice: PlayerTrackNotice) {
        lastNotice = notice
        onNotice?(notice)
    }
}
