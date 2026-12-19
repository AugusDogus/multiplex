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

    /// Full desired stream pair to persist on PMS (`subtitleStreamID: 0` represents subtitles Off).
    public var streamSelection: TrackStreamSelection {
        TrackStreamSelection(
            audioStreamID: selectedAudioID,
            subtitleStreamID: selectedSubtitleID ?? 0
        )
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
    /// `restoreError` is non-nil when a compensating PUT to undo prior PMS drift also failed.
    case failed(rolledBackTo: TrackSwitchState, error: PlexError, restoreError: PlexError?)
}

/// Final outcome of a serialized barrier operation (such as a quality switch or reload retry).
public enum TrackSwitchBarrierOutcome: Sendable, Equatable {
    /// All prior in-flight switches finished and this barrier remained latest; caller must reload at `snapshot`.
    case executed(state: TrackSwitchState, snapshot: LivePlaybackSnapshot)
    /// A newer switch, barrier, or session reset superseded this barrier before it ran.
    case superseded
    /// Compensating PMS reconciliation failed; active state was rolled back to `rolledBackTo`,
    /// and caller must abort the barrier and preserve existing playback.
    case reconciliationFailed(rolledBackTo: TrackSwitchState, error: PlexError)
}

/// Serializes Plex track-switch persistence (`PUT /library/parts/{id}`) with a monotonic generation counter.
///
/// Guarantees:
/// - In-flight server requests execute strictly sequentially so PMS never receives out-of-order updates,
///   even across item resets, quality changes, or retries.
/// - Queued switches superseded by a newer pick or barrier are skipped before they hit PMS.
/// - Reloads and commits occur only after server persistence succeeds for the latest ticket.
/// - Failures roll `activeState` back to `committedState` with zero stream reload.
/// - Live playback position and play/pause status are sampled AFTER persistence completes.
@MainActor
public final class TrackSwitchCoordinator: Sendable {
    public private(set) var generation: UInt64 = 0
    public private(set) var committedState: TrackSwitchState
    public private(set) var activeState: TrackSwitchState
    /// Last stream pair known to have succeeded on PMS during the active item session,
    /// including any superseded `PUT` that landed on the server.
    public private(set) var persistedSelection: TrackStreamSelection?

    private var sessionID: UInt64 = 0
    private var pendingSelection = TrackStreamSelection()
    private var tailTask: Task<Void, Never>?
    private var tailToken: UInt64 = 0

    public init(initialState: TrackSwitchState = TrackSwitchState()) {
        self.committedState = initialState
        self.activeState = initialState
    }

    private func recordPersisted(_ payload: TrackStreamSelection, session: UInt64) {
        guard sessionID == session else { return }
        var next = persistedSelection ?? committedState.streamSelection
        next.merge(payload)
        persistedSelection = next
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

    /// Supersedes any in-flight switches and sets both committed and active state to `state`
    /// without dropping `tailTask`, so any in-flight `PUT /library/parts/{id}` still drains
    /// strictly before a subsequent switch or barrier begins.
    public func reset(to state: TrackSwitchState = TrackSwitchState()) {
        sessionID &+= 1
        generation &+= 1
        committedState = state
        activeState = state
        pendingSelection = TrackStreamSelection()
        persistedSelection = nil
    }

    /// Updates committed/active Plex stream IDs when item metadata finishes enriching without an intervening switch.
    ///
    /// Preserves any existing `persistedSelection` drift so a subsequent barrier or failed switch
    /// still reconciles PMS if a superseded write already landed during the active item session.
    /// `persistedSelection` is only cleared on `reset(to:)` for a new item.
    public func syncCommitted(audioID: Int?, subtitleID: Int?) {
        committedState.selectedAudioID = audioID
        committedState.selectedSubtitleID = subtitleID
        activeState.selectedAudioID = audioID
        activeState.selectedSubtitleID = subtitleID
    }

    /// Aligns committed/active subtitle delivery flags when playback planning forces a transcode
    /// (for example on an incompatible MKV container) without superseding the active generation.
    public func syncSubtitleDelivery(isBurning: Bool, mode: SubtitleDeliveryMode?) {
        committedState.isBurningSubtitles = isBurning
        committedState.subtitleDeliveryMode = mode
        activeState.isBurningSubtitles = isBurning
        activeState.subtitleDeliveryMode = mode
    }

    /// Commits a local-only (offline) switch immediately, superseding any earlier async switch.
    public func commitLocal(_ state: TrackSwitchState) {
        reset(to: state)
    }

    /// Serializes a non-`PUT` barrier (such as a quality switch or reload retry) strictly after any
    /// currently in-flight `PUT /library/parts/{id}` without dropping `tailTask`.
    ///
    /// Guarantees:
    /// 1. Advances `generation` immediately to supersede queued (not-yet-started) switches and suppress
    ///    stale reloads from any currently in-flight `PUT`.
    /// 2. Awaits any currently in-flight `tailTask` before reading live playback state or mutating state.
    /// 3. If a superseded `PUT` drifted PMS away from `committedState.streamSelection`, runs a
    ///    compensating `reconcilePersist` with `committedState`'s full pair before completing. If
    ///    reconciliation fails, leaves `persistedSelection` drifted, resets `activeState` to
    ///    `committedState`, aborts without calling `transformState`/`readLiveSnapshot`, and returns
    ///    `.reconciliationFailed(rolledBackTo: committedState, error: error)`.
    /// 4. Chains onto `tailTask` so any subsequent `submit` or barrier runs strictly after this barrier.
    @discardableResult
    public func enqueueBarrier(
        transformState: @escaping @MainActor (TrackSwitchState) -> TrackSwitchState = { $0 },
        isContextValid: @escaping @MainActor () -> Bool = { true },
        reconcilePersist: (@Sendable (TrackStreamSelection) async throws(PlexError) -> Void)? = nil,
        readLiveSnapshot: @escaping @MainActor () -> LivePlaybackSnapshot,
        onComplete: @escaping @MainActor (TrackSwitchBarrierOutcome) -> Void = { _ in }
    ) -> Task<TrackSwitchBarrierOutcome, Never> {
        generation &+= 1
        let ticket = generation
        let mySession = sessionID
        activeState = committedState
        pendingSelection = TrackStreamSelection()
        let previousTask = tailTask
        tailToken &+= 1
        let myTailToken = tailToken

        let task = Task<TrackSwitchBarrierOutcome, Never> { @MainActor [weak self] in
            if let previousTask {
                await previousTask.value
            }

            guard let self else {
                onComplete(.superseded)
                return .superseded
            }
            defer {
                if self.tailToken == myTailToken {
                    self.tailTask = nil
                }
            }

            guard self.generation == ticket, isContextValid() else {
                onComplete(.superseded)
                return .superseded
            }

            let expectedSelection = self.committedState.streamSelection
            if let reconcilePersist,
               let persisted = self.persistedSelection,
               persisted != expectedSelection {
                do throws(PlexError) {
                    try await reconcilePersist(expectedSelection)
                    self.recordPersisted(expectedSelection, session: mySession)
                } catch {
                    guard self.generation == ticket, isContextValid() else {
                        onComplete(.superseded)
                        return .superseded
                    }
                    // Keep `persistedSelection` at its drifted value so a subsequent retry reconciles PMS.
                    let rolledBack = self.committedState
                    self.activeState = rolledBack
                    self.pendingSelection = TrackStreamSelection()
                    let outcome: TrackSwitchBarrierOutcome = .reconciliationFailed(
                        rolledBackTo: rolledBack,
                        error: error
                    )
                    onComplete(outcome)
                    return outcome
                }
                guard self.generation == ticket, isContextValid() else {
                    onComplete(.superseded)
                    return .superseded
                }
            }

            let nextState = transformState(self.committedState)
            self.committedState = nextState
            self.activeState = nextState
            self.pendingSelection = TrackStreamSelection()

            let outcome: TrackSwitchBarrierOutcome = .executed(
                state: nextState,
                snapshot: readLiveSnapshot()
            )
            onComplete(outcome)
            return outcome
        }

        tailTask = Task<Void, Never> { _ = await task.value }
        return task
    }

    /// Submits a serialized server-persisted track switch.
    @discardableResult
    public func submit(
        selection: TrackStreamSelection,
        proposedState: TrackSwitchState,
        isTranscoding: @escaping @MainActor () -> Bool = { false },
        forceReload: @escaping @MainActor () -> Bool = { false },
        isContextValid: @escaping @MainActor () -> Bool = { true },
        persist: @escaping @Sendable (TrackStreamSelection) async throws(PlexError) -> Void,
        readLiveSnapshot: @escaping @MainActor () -> LivePlaybackSnapshot,
        onComplete: @escaping @MainActor (TrackSwitchOutcome) -> Void = { _ in }
    ) -> Task<TrackSwitchOutcome, Never> {
        generation &+= 1
        let ticket = generation
        let mySession = sessionID
        activeState = proposedState
        pendingSelection.merge(selection)
        let previousTask = tailTask
        tailToken &+= 1
        let myTailToken = tailToken

        let task = Task<TrackSwitchOutcome, Never> { @MainActor [weak self] in
            if let previousTask {
                await previousTask.value
            }

            guard let self else {
                onComplete(.superseded)
                return .superseded
            }
            defer {
                if self.tailToken == myTailToken {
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
                self.recordPersisted(payload, session: mySession)
            } catch let persistError {
                guard self.generation == ticket, isContextValid() else {
                    onComplete(.superseded)
                    return .superseded
                }
                self.pendingSelection = TrackStreamSelection()
                let expectedSelection = self.committedState.streamSelection
                var restoreError: PlexError?
                if let persisted = self.persistedSelection, persisted != expectedSelection {
                    do throws(PlexError) {
                        try await persist(expectedSelection)
                        self.recordPersisted(expectedSelection, session: mySession)
                    } catch let compensatingError {
                        // Compensating restore failed; leave `persistedSelection` at the drifted
                        // value so a later barrier or switch reconciles PMS, and surface the error.
                        restoreError = compensatingError
                    }
                    guard self.generation == ticket, isContextValid() else {
                        onComplete(.superseded)
                        return .superseded
                    }
                }
                let rolledBack = self.committedState
                self.activeState = rolledBack
                self.pendingSelection = TrackStreamSelection()
                let outcome: TrackSwitchOutcome = .failed(
                    rolledBackTo: rolledBack,
                    error: persistError,
                    restoreError: restoreError
                )
                onComplete(outcome)
                return outcome
            }

            guard self.generation == ticket, isContextValid() else {
                onComplete(.superseded)
                return .superseded
            }

            let needsReload = forceReload() || Self.requiresReload(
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
