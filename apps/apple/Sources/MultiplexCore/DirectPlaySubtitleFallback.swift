import Foundation

/// Action the player should take for audio after native tracks load or metadata enriches.
public enum DirectPlayAudioAction: Sendable, Equatable {
    /// No audio change is required.
    case none
    /// Select the matched native AVPlayer audio track by ID.
    case selectNativeAudio(trackID: String)
    /// Trigger a one-shot HLS audio-remux fallback barrier for an unmatched Direct Play audio stream.
    case triggerAudioRemuxFallback(audioID: Int)
    /// The selected audio track is unavailable natively and cannot fall back to server remux
    /// (for example during offline or local-file playback). Surface a clear notice to the user.
    case unavailableNatively(audioID: Int, streamLabel: String)
}

/// Action the player should take for subtitles after native tracks load or metadata enriches.
public enum DirectPlaySubtitleAction: Sendable, Equatable {
    /// No subtitle change is required.
    case none
    /// Deselect any active native AVPlayer subtitle track (for example when burning or rendering sidecar cues).
    case clearNativeSubtitle
    /// Select the matched native AVPlayer subtitle track by ID.
    case selectNativeSubtitle(trackID: String)
    /// Trigger a one-shot server burn-in fallback barrier for an unmatched Direct Play subtitle stream.
    case triggerBurnFallback(subtitleID: Int)
}

/// Pure, deterministic state machine for Direct Play unmatched-track detection and one-shot fallbacks
/// (embedded subtitle burn-in and unmatched audio HLS remux).
///
/// Tracks:
/// - `unmatchedEmbeddedSubtitleIDs`: embedded Plex subtitle stream IDs that AVPlayer did not expose
///   during an Original Direct Play load. Preserved across quality reloads (`720p -> Original`) for the
///   same item so returning to `Original` keeps burning instead of looping back to invisible Direct Play.
/// - `attemptedBurnFallbackIDs`: subtitle IDs for which the one-shot burn fallback barrier has already fired
///   for the current item, preventing infinite reload loops if a reload or reconciliation fails.
/// - `unmatchedAudioIDs`: Plex audio stream IDs that AVPlayer did not expose during an Original Direct Play
///   load. Preserved across quality reloads (`720p -> Original`) so returning to `Original` keeps HLS audio remux.
/// - `attemptedAudioFallbackIDs`: audio IDs for which the one-shot HLS audio-remux fallback barrier has already
///   fired for the current item, preventing infinite reload loops if a reload or reconciliation fails.
/// - `tracksLoadedForCurrentLoad`: whether native AVPlayer tracks have finished loading for the current asset load.
public struct DirectPlaySubtitleFallback: Sendable, Equatable {
    public private(set) var unmatchedEmbeddedSubtitleIDs: Set<Int> = []
    public private(set) var attemptedBurnFallbackIDs: Set<Int> = []
    public private(set) var unmatchedAudioIDs: Set<Int> = []
    public private(set) var attemptedAudioFallbackIDs: Set<Int> = []
    private var notifiedUnavailableAudioIDs: Set<Int> = []
    public private(set) var tracksLoadedForCurrentLoad = false

    public init() {}

    /// Clears all per-item subtitle and audio fallback state when switching to a new item or stopping playback.
    public mutating func reset() {
        unmatchedEmbeddedSubtitleIDs.removeAll()
        attemptedBurnFallbackIDs.removeAll()
        unmatchedAudioIDs.removeAll()
        attemptedAudioFallbackIDs.removeAll()
        notifiedUnavailableAudioIDs.removeAll()
        tracksLoadedForCurrentLoad = false
    }

    /// Marks the start of a new player asset load for the same item (such as a quality switch or fallback reload).
    /// Preserves remembered unmatched and attempted fallback IDs.
    public mutating func beginLoad() {
        tracksLoadedForCurrentLoad = false
    }

    /// Marks that native AVPlayer tracks have finished loading for the current asset load.
    public mutating func markTracksLoaded() {
        tracksLoadedForCurrentLoad = true
    }

    /// Returns whether `subtitleID` is not known to be unmatched on native Direct Play.
    public func isNativeTrackMatched(for subtitleID: Int) -> Bool {
        !unmatchedEmbeddedSubtitleIDs.contains(subtitleID)
    }

    /// Returns whether `audioID` is not known to be unmatched on native Direct Play.
    public func isNativeAudioMatched(for audioID: Int) -> Bool {
        !unmatchedAudioIDs.contains(audioID)
    }

    /// Computes the effective subtitle delivery mode for `subtitle`, incorporating remembered
    /// unmatched-subtitle state across quality reloads (`720p -> Original`).
    public func effectiveSubtitleMode(
        for subtitle: MediaStream?,
        quality: PlaybackQuality,
        forceHLSAudioRemux: Bool = false,
        forceTranscode: Bool = false,
        nativeTrackMatchedOverride: Bool? = nil
    ) -> SubtitleDeliveryMode? {
        let nativeMatched: Bool = if let override = nativeTrackMatchedOverride {
            override
        } else if let subtitle {
            isNativeTrackMatched(for: subtitle.id)
        } else {
            true
        }
        return PlaybackPlanner.effectiveSubtitleMode(
            for: subtitle,
            quality: quality,
            forceHLSAudioRemux: forceHLSAudioRemux,
            forceTranscode: forceTranscode,
            nativeTrackMatched: nativeMatched
        )
    }

    /// Returns a `TrackSwitchState` whose audio-remux and subtitle delivery flags are reconciled for `item`
    /// and `quality` using remembered unmatched-track state.
    public func reconciledTrackState(
        _ state: TrackSwitchState,
        for item: MediaItem,
        quality: PlaybackQuality
    ) -> TrackSwitchState {
        var updated = state
        if let audioID = state.selectedAudioID, !isNativeAudioMatched(for: audioID) {
            updated.forceHLSAudioRemux = true
        }
        let selectedSubtitle = state.selectedSubtitleID.flatMap { id in
            item.subtitleStreams.first(where: { $0.id == id })
        }
        let mode = effectiveSubtitleMode(
            for: selectedSubtitle,
            quality: quality,
            forceHLSAudioRemux: updated.forceHLSAudioRemux
        )
        updated.subtitleDeliveryMode = mode
        updated.isBurningSubtitles = (mode == .burn)
        return updated
    }

    /// Records the match result when the user manually selects an audio stream on Direct Play
    /// and returns whether native playback can play it without server HLS audio remux.
    public mutating func observeManualAudioSelection(
        audioID: Int,
        matchedNativeTrack: Bool,
        isDirectPlayOriginal: Bool
    ) -> Bool {
        if matchedNativeTrack {
            unmatchedAudioIDs.remove(audioID)
            notifiedUnavailableAudioIDs.remove(audioID)
            return true
        }
        if isDirectPlayOriginal, tracksLoadedForCurrentLoad {
            unmatchedAudioIDs.insert(audioID)
        }
        return false
    }

    /// Evaluates loaded native audio tracks against the active Plex audio selection and decides
    /// whether to select a native track, do nothing, trigger a one-shot HLS audio-remux fallback
    /// barrier, or surface an offline/local unavailable-audio notice.
    public mutating func evaluateAudioTracks(
        selectedAudioID: Int?,
        plexAudioStreams: [MediaStream],
        nativeAudioTracks: [MediaTrackDescriptor],
        selectedNativeAudioIDs: Set<String>,
        forceHLSAudioRemux: Bool,
        quality: PlaybackQuality,
        hasActiveTranscodeSession: Bool,
        isLocalFile: Bool = false,
        canTriggerAudioRemuxFallback: Bool
    ) -> DirectPlayAudioAction {
        if forceHLSAudioRemux || hasActiveTranscodeSession {
            return .none
        }

        guard let audioID = selectedAudioID,
              let stream = plexAudioStreams.first(where: { $0.id == audioID })
        else { return .none }

        if let matched = MediaStreamMatcher.match(
            stream: stream,
            in: nativeAudioTracks,
            plexStreams: plexAudioStreams
        ) {
            unmatchedAudioIDs.remove(stream.id)
            notifiedUnavailableAudioIDs.remove(stream.id)
            return selectedNativeAudioIDs.contains(matched.id)
                ? .none
                : .selectNativeAudio(trackID: matched.id)
        }

        guard tracksLoadedForCurrentLoad else { return .none }

        if isLocalFile || !canTriggerAudioRemuxFallback {
            if notifiedUnavailableAudioIDs.insert(stream.id).inserted {
                return .unavailableNatively(audioID: stream.id, streamLabel: stream.label)
            }
            return .none
        }

        guard quality == .original else { return .none }

        unmatchedAudioIDs.insert(stream.id)
        if attemptedAudioFallbackIDs.insert(stream.id).inserted {
            return .triggerAudioRemuxFallback(audioID: stream.id)
        }
        return .none
    }

    /// Pure state transform used by the one-shot audio-remux fallback barrier.
    public func applyAudioRemuxFallback(
        to committed: TrackSwitchState,
        audioID: Int,
        for item: MediaItem,
        quality: PlaybackQuality
    ) -> TrackSwitchState {
        guard committed.selectedAudioID == audioID, !committed.forceHLSAudioRemux else {
            return committed
        }
        var updated = committed
        updated.forceHLSAudioRemux = true
        return reconciledTrackState(updated, for: item, quality: quality)
    }

    /// Records the match result when the user manually selects an embedded text subtitle stream
    /// and returns whether native playback can render it without server burn-in.
    public mutating func observeManualSelection(
        subtitleID: Int,
        matchedNativeTrack: Bool,
        isDirectPlayOriginal: Bool,
        isBurningSubtitles: Bool
    ) -> Bool {
        if matchedNativeTrack {
            unmatchedEmbeddedSubtitleIDs.remove(subtitleID)
            return true
        }
        if isDirectPlayOriginal, !isBurningSubtitles, tracksLoadedForCurrentLoad {
            unmatchedEmbeddedSubtitleIDs.insert(subtitleID)
        }
        return false
    }

    /// Evaluates loaded native subtitle tracks against the active Plex subtitle selection and
    /// decides whether to select a native track, clear native tracks, do nothing, or trigger
    /// a one-shot burn fallback barrier.
    public mutating func evaluateSubtitleTracks(
        selectedSubtitleID: Int?,
        plexSubtitleStreams: [MediaStream],
        nativeSubtitleTracks: [MediaTrackDescriptor],
        selectedNativeSubtitleIDs: Set<String>,
        isBurningSubtitles: Bool,
        subtitleDeliveryMode: SubtitleDeliveryMode?,
        quality: PlaybackQuality,
        forceHLSAudioRemux: Bool,
        hasActiveTranscodeSession: Bool,
        canTriggerBurnFallback: Bool
    ) -> DirectPlaySubtitleAction {
        if isBurningSubtitles || subtitleDeliveryMode == .burn {
            return selectedNativeSubtitleIDs.isEmpty ? .none : .clearNativeSubtitle
        }

        guard let subID = selectedSubtitleID,
              let stream = plexSubtitleStreams.first(where: { $0.id == subID })
        else { return .none }

        if stream.isSidecarTextSubtitle {
            return selectedNativeSubtitleIDs.isEmpty ? .none : .clearNativeSubtitle
        }

        let isDirectPlayOriginal = tracksLoadedForCurrentLoad
            && !hasActiveTranscodeSession
            && quality == .original
            && !forceHLSAudioRemux

        // Nothing burns this one in, so the running transcode was started without it.
        let isMissingFromTranscode = hasActiveTranscodeSession

        if stream.isImageSubtitle {
            if isDirectPlayOriginal || isMissingFromTranscode, canTriggerBurnFallback,
               attemptedBurnFallbackIDs.insert(stream.id).inserted {
                return .triggerBurnFallback(subtitleID: stream.id)
            }
            return .none
        }

        if let matched = MediaStreamMatcher.match(
            stream: stream,
            in: nativeSubtitleTracks,
            plexStreams: plexSubtitleStreams
        ) {
            unmatchedEmbeddedSubtitleIDs.remove(stream.id)
            return selectedNativeSubtitleIDs.contains(matched.id)
                ? .none
                : .selectNativeSubtitle(trackID: matched.id)
        }

        if isDirectPlayOriginal { unmatchedEmbeddedSubtitleIDs.insert(stream.id) }
        if isDirectPlayOriginal || isMissingFromTranscode, canTriggerBurnFallback,
           attemptedBurnFallbackIDs.insert(stream.id).inserted {
            return .triggerBurnFallback(subtitleID: stream.id)
        }

        return .none
    }

    /// Pure state transform used by the one-shot burn fallback barrier.
    public static func applyBurnFallback(
        to committed: TrackSwitchState,
        subtitleID: Int
    ) -> TrackSwitchState {
        guard committed.selectedSubtitleID == subtitleID, !committed.isBurningSubtitles else {
            return committed
        }
        var updated = committed
        updated.isBurningSubtitles = true
        updated.subtitleDeliveryMode = .burn
        return updated
    }
}
