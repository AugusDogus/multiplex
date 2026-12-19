import Foundation

/// Active Plex track and delivery state for the currently playing item.
public struct TrackSwitchState: Sendable, Equatable {
    public var selectedAudioID: Int?
    public var selectedSubtitleID: Int?
    public var isBurningSubtitles: Bool
    public var subtitleDeliveryMode: SubtitleDeliveryMode?
    public var forceHLSAudioRemux: Bool

    public init(
        selectedAudioID: Int? = nil,
        selectedSubtitleID: Int? = nil,
        isBurningSubtitles: Bool = false,
        subtitleDeliveryMode: SubtitleDeliveryMode? = nil,
        forceHLSAudioRemux: Bool = false
    ) {
        self.selectedAudioID = selectedAudioID
        self.selectedSubtitleID = selectedSubtitleID
        self.isBurningSubtitles = isBurningSubtitles
        self.subtitleDeliveryMode = subtitleDeliveryMode
        self.forceHLSAudioRemux = forceHLSAudioRemux
    }
}

/// Live playback position and autoplay state sampled immediately before reloading a stream.
public struct LivePlaybackSnapshot: Sendable, Equatable {
    public let positionMs: UInt64
    public let autoplay: Bool

    public init(positionMs: UInt64, autoplay: Bool) {
        self.positionMs = positionMs
        self.autoplay = autoplay
    }
}

/// Stream-selection parameters sent to PMS via `PUT /library/parts/{partID}`.
public struct TrackStreamSelection: Sendable, Equatable {
    public var audioStreamID: Int?
    public var subtitleStreamID: Int?

    public init(audioStreamID: Int? = nil, subtitleStreamID: Int? = nil) {
        self.audioStreamID = audioStreamID
        self.subtitleStreamID = subtitleStreamID
    }

    public var isEmpty: Bool {
        audioStreamID == nil && subtitleStreamID == nil
    }

    public mutating func merge(_ newer: TrackStreamSelection) {
        if let audio = newer.audioStreamID {
            audioStreamID = audio
        }
        if let subtitle = newer.subtitleStreamID {
            subtitleStreamID = subtitle
        }
    }
}

/// Final outcome of one serialized track-switch ticket.
public enum TrackSwitchOutcome: Sendable, Equatable {
    /// Server selection persisted and committed with no stream reload required.
    case committed(state: TrackSwitchState)
    /// Server selection persisted and committed; caller must reload at the live snapshot.
    case reloadRequired(state: TrackSwitchState, snapshot: LivePlaybackSnapshot)
    /// A newer switch or session reset superseded this ticket; caller must ignore it.
    case superseded
    /// Server persistence failed; active state was rolled back to the last committed state with zero reload.
    case failed(rolledBackTo: TrackSwitchState, error: PlexError)
}

/// Serializes Plex track-switch persistence (`PUT /library/parts/{id}`) with a monotonic generation counter.
///
/// Guarantees:
/// - In-flight server requests execute strictly sequentially so PMS never receives out-of-order updates.
/// - Queued switches superseded by a newer pick are skipped before they hit PMS.
/// - Reloads and commits occur only after server persistence succeeds for the latest ticket.
/// - Failures roll `activeState` back to `committedState` with zero stream reload.
/// - Live playback position and play/pause status are sampled AFTER persistence completes.
@MainActor
public final class TrackSwitchCoordinator: Sendable {
    public private(set) var generation: UInt64 = 0
    public private(set) var committedState: TrackSwitchState
    public private(set) var activeState: TrackSwitchState

    private var pendingSelection = TrackStreamSelection()
    private var tailTask: Task<Void, Never>?

    public init(initialState: TrackSwitchState = TrackSwitchState()) {
        self.committedState = initialState
        self.activeState = initialState
    }

    /// Returns whether moving from `committed` to `proposed` requires reloading the media stream.
    public static func requiresReload(
        from committed: TrackSwitchState,
        to proposed: TrackSwitchState,
        isTranscoding: Bool = false
    ) -> Bool {
        if proposed.isBurningSubtitles != committed.isBurningSubtitles { return true }
        if proposed.subtitleDeliveryMode != committed.subtitleDeliveryMode { return true }
        if proposed.forceHLSAudioRemux != committed.forceHLSAudioRemux { return true }
        if proposed.isBurningSubtitles, proposed.selectedSubtitleID != committed.selectedSubtitleID { return true }
        if (proposed.forceHLSAudioRemux || isTranscoding), proposed.selectedAudioID != committed.selectedAudioID { return true }
        return false
    }

    /// Supersedes any in-flight switches and sets both committed and active state to `state`.
    public func reset(to state: TrackSwitchState = TrackSwitchState()) {
        generation &+= 1
        committedState = state
        activeState = state
        pendingSelection = TrackStreamSelection()
        tailTask = nil
    }

    /// Updates committed/active Plex stream IDs when item metadata finishes enriching without an intervening switch.
    public func syncCommitted(audioID: Int?, subtitleID: Int?) {
        committedState.selectedAudioID = audioID
        committedState.selectedSubtitleID = subtitleID
        activeState.selectedAudioID = audioID
        activeState.selectedSubtitleID = subtitleID
    }

    /// Commits a local-only (offline) switch immediately, superseding any earlier async switch.
    public func commitLocal(_ state: TrackSwitchState) {
        reset(to: state)
    }

    /// Submits a serialized server-persisted track switch.
    @discardableResult
    public func submit(
        selection: TrackStreamSelection,
        proposedState: TrackSwitchState,
        isTranscoding: @escaping @MainActor () -> Bool = { false },
        isContextValid: @escaping @MainActor () -> Bool = { true },
        persist: @escaping @Sendable (TrackStreamSelection) async throws(PlexError) -> Void,
        readLiveSnapshot: @escaping @MainActor () -> LivePlaybackSnapshot,
        onComplete: @escaping @MainActor (TrackSwitchOutcome) -> Void = { _ in }
    ) -> Task<TrackSwitchOutcome, Never> {
        generation &+= 1
        let ticket = generation
        activeState = proposedState
        pendingSelection.merge(selection)
        let previousTask = tailTask

        let task = Task<TrackSwitchOutcome, Never> { @MainActor [weak self] in
            if let previousTask {
                await previousTask.value
            }

            guard let self else {
                onComplete(.superseded)
                return .superseded
            }
            defer {
                if self.generation == ticket {
                    self.tailTask = nil
                }
            }

            guard self.generation == ticket, isContextValid() else {
                onComplete(.superseded)
                return .superseded
            }

            let payload = self.pendingSelection
            do throws(PlexError) {
                try await persist(payload)
            } catch {
                guard self.generation == ticket, isContextValid() else {
                    onComplete(.superseded)
                    return .superseded
                }
                let rolledBack = self.committedState
                self.activeState = rolledBack
                self.pendingSelection = TrackStreamSelection()
                let outcome: TrackSwitchOutcome = .failed(rolledBackTo: rolledBack, error: error)
                onComplete(outcome)
                return outcome
            }

            guard self.generation == ticket, isContextValid() else {
                onComplete(.superseded)
                return .superseded
            }

            let needsReload = Self.requiresReload(
                from: self.committedState,
                to: proposedState,
                isTranscoding: isTranscoding()
            )
            self.committedState = proposedState
            self.activeState = proposedState
            self.pendingSelection = TrackStreamSelection()

            let outcome: TrackSwitchOutcome
            if needsReload {
                outcome = .reloadRequired(state: proposedState, snapshot: readLiveSnapshot())
            } else {
                outcome = .committed(state: proposedState)
            }
            onComplete(outcome)
            return outcome
        }

        tailTask = Task<Void, Never> { _ = await task.value }
        return task
    }
}
