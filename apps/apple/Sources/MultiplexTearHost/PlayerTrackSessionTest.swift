import Dispatch
import Foundation
import MultiplexCore
import TearHost

// MARK: - PlayerTrackSessionHost (REAL MultiplexCore.PlayerTrackSession + TrackSwitchCoordinator)

enum PutResolution: String, Codable, Sendable, Equatable {
    case ok
    case failNotApplied
    case failAppliedAmbiguous
}

enum TrackHostAction: Codable, Sendable, Equatable {
    case selectAudio(streamID: Int)
    case selectSubtitle(streamID: Int?)
    case setQuality(quality: String)
    case resolvePut(resolution: PutResolution)
    case retryCurrent
    case resetItem(audioID: Int)
}

struct TrackHostReply: Codable, Sendable, Equatable {
    let accepted: Bool
    let generation: UInt64
    let inFlightPut: Bool
    let activeTaskCount: Int
    let maxConcurrentPuts: Int
    let reloadCount: Int
    let failedReloadViolation: Bool
    let committedAudioID: Int?
    let committedSubtitleID: Int?
    let activeAudioID: Int?
    let activeSubtitleID: Int?
    let quality: String
    let pendingQuality: String?
    let serverPersistenceState: String
    let serverAudioID: Int?
    let serverSubtitleID: Int?
}

struct TrackHostSnap: Codable, Sendable, Equatable {
    let generation: UInt64
    let inFlightPut: Bool
    let activeTaskCount: Int
    let maxConcurrentPuts: Int
    let reloadCount: Int
    let failedReloadViolation: Bool
    let visibleAudioID: Int?
    let visibleSubtitleID: Int?
    let visiblePendingQuality: String?
    let pushedVisibleMatches: Bool
    let committedAudioID: Int?
    let committedSubtitleID: Int?
    let activeAudioID: Int?
    let activeSubtitleID: Int?
    let quality: String
    let serverPersistenceState: String
    let persistedAudioID: Int?
    let persistedSubtitleID: Int?
    let serverAudioID: Int?
    let serverSubtitleID: Int?
    let lastCompletedClean: Bool
}

/// Synchronized box for bridging one `@MainActor` async callback back to a blocking `TearHostApp` call.
private final class SyncBox<Value>: @unchecked Sendable {
    var value: Value?
}

/// Deterministic single-slot PMS `PUT /library/parts/{id}` simulator synchronized on `@MainActor`.
@MainActor
private final class DeterministicPMSGate {
    struct InFlight {
        let selection: TrackStreamSelection
        let continuation: CheckedContinuation<Result<Void, PlexError>, Never>
    }

    private(set) var activeConcurrent = 0
    private(set) var maxConcurrent = 0
    private(set) var serverSelection: TrackStreamSelection
    private var pending: InFlight?
    private var arrivalWaiter: (() -> Void)?

    init(initialSelection: TrackStreamSelection) {
        self.serverSelection = initialSelection
    }

    var hasInFlight: Bool { pending != nil }

    func resetServer(to selection: TrackStreamSelection) {
        serverSelection = selection
    }

    func setArrivalWaiter(_ callback: @escaping () -> Void) {
        arrivalWaiter = callback
    }

    func persist(_ selection: TrackStreamSelection) async throws(PlexError) {
        activeConcurrent += 1
        maxConcurrent = max(maxConcurrent, activeConcurrent)
        defer { activeConcurrent -= 1 }

        let result = await withCheckedContinuation { (continuation: CheckedContinuation<Result<Void, PlexError>, Never>) in
            self.pending = InFlight(selection: selection, continuation: continuation)
            if let waiter = self.arrivalWaiter {
                self.arrivalWaiter = nil
                waiter()
            }
        }
        switch result {
        case .success:
            return
        case let .failure(error):
            throw error
        }
    }

    func finishInFlight(_ resolution: PutResolution) {
        guard let current = pending else { return }
        pending = nil
        switch resolution {
        case .ok:
            serverSelection.merge(current.selection)
            current.continuation.resume(returning: .success(()))
        case .failNotApplied:
            current.continuation.resume(returning: .failure(.httpStatus(
                operation: "Select media streams for part 101",
                url: "http://127.0.0.1:32401/library/parts/101",
                status: 503
            )))
        case .failAppliedAmbiguous:
            serverSelection.merge(current.selection)
            current.continuation.resume(returning: .failure(.httpStatus(
                operation: "Select media streams for part 101",
                url: "http://127.0.0.1:32401/library/parts/101",
                status: 504
            )))
        }
    }
}

/// Runs REAL `MultiplexCore.PlayerTrackSession` + `TrackSwitchCoordinator` on `@MainActor`.
@MainActor
private final class PlayerTrackSessionDriver {
    let session: PlayerTrackSession
    let gate: DeterministicPMSGate
    let item: MediaItem
    let nativeAudio: [MediaTrackDescriptor]
    let nativeSubtitles: [MediaTrackDescriptor]
    let bug: String?

    var activeTaskCount = 0
    var reloadCount = 0
    var failedReloadViolation = false
    var lastCompletedClean = true
    var lastPushedVisible: PlayerVisibleTrackState
    var livePositionMs: UInt64 = 15_000

    private var quiescentWaiter: (() -> Void)?

    private static let fixtureItemJSON = """
    {
      "ratingKey": "5001",
      "key": "/library/metadata/5001",
      "type": "movie",
      "title": "Multiplex Test Film",
      "Media": [
        {
          "container": "mp4",
          "duration": 3600000,
          "videoCodec": "h264",
          "audioCodec": "aac",
          "width": 1920,
          "height": 1080,
          "Part": [
            {
              "id": 101,
              "key": "/library/parts/101/file.mp4",
              "container": "mp4",
              "duration": 3600000,
              "Stream": [
                { "id": 1, "streamType": 2, "index": 0, "codec": "aac", "language": "English", "languageCode": "eng", "channels": 2, "selected": true, "default": true },
                { "id": 2, "streamType": 2, "index": 1, "codec": "ac3", "language": "Spanish", "languageCode": "spa", "channels": 6 },
                { "id": 3, "streamType": 2, "index": 2, "codec": "dca", "language": "Japanese", "languageCode": "jpn", "channels": 6 },
                { "id": 10, "streamType": 3, "index": 3, "codec": "mov_text", "language": "English", "languageCode": "eng" },
                { "id": 11, "streamType": 3, "index": 4, "codec": "pgs", "language": "English", "languageCode": "eng" },
                { "id": 12, "streamType": 3, "index": 5, "key": "/library/streams/12", "codec": "srt", "language": "Spanish", "languageCode": "spa" }
              ]
            }
          ]
        }
      ]
    }
    """

    init(bug: String?) throws {
        self.bug = bug
        self.item = try JSONDecoder().decode(MediaItem.self, from: Data(Self.fixtureItemJSON.utf8))
        self.nativeAudio = [
            MediaTrackDescriptor(id: "av-audio-0", index: 0, displayName: "English", languageCode: "eng"),
            MediaTrackDescriptor(id: "av-audio-1", index: 1, displayName: "Spanish", languageCode: "spa"),
        ]
        self.nativeSubtitles = [
            MediaTrackDescriptor(id: "av-sub-0", index: 0, displayName: "English", languageCode: "eng"),
        ]

        let initial = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: nil)
        self.session = PlayerTrackSession(initialState: initial, quality: .original)
        self.session.markTracksLoaded()
        self.gate = DeterministicPMSGate(initialSelection: initial.streamSelection)
        self.lastPushedVisible = session.visibleState

        self.session.onVisibleStateChanged = { [weak self] visible in
            self?.lastPushedVisible = visible
        }
    }

    func checkQuiescent() {
        if gate.hasInFlight || activeTaskCount == 0 {
            if let waiter = quiescentWaiter {
                quiescentWaiter = nil
                waiter()
            }
        }
    }

    func setQuiescentWaiter(_ callback: @escaping () -> Void) {
        if gate.hasInFlight || activeTaskCount == 0 {
            callback()
            return
        }
        quiescentWaiter = callback
        gate.setArrivalWaiter { [weak self] in
            self?.checkQuiescent()
        }
    }

    func perform(_ action: TrackHostAction, completion: @escaping @Sendable (TrackHostReply) -> Void) {
        switch action {
        case let .selectAudio(streamID):
            livePositionMs += 250
            let hadInFlight = gate.hasInFlight
            let task = session.selectAudioStream(
                streamID,
                in: item,
                nativeAudioTracks: nativeAudio,
                nativeSubtitleTracks: nativeSubtitles,
                serverName: "TestPMS",
                partID: 101,
                isTranscoding: { [weak self] in
                    guard let self else { return false }
                    return self.session.quality.forceTranscode || self.session.isBurningSubtitles || self.session.forceHLSAudioRemux
                },
                persist: { [weak self] selection throws(PlexError) in
                    guard let self else { return }
                    try await self.gate.persist(selection)
                },
                readLiveSnapshot: { [weak self] in
                    LivePlaybackSnapshot(positionMs: self?.livePositionMs ?? 0, autoplay: true)
                },
                onReload: { [weak self] _, _ in
                    guard let self else { return }
                    self.reloadCount += 1
                    self.session.markLoaded(quality: self.session.quality)
                }
            )
            if let task {
                activeTaskCount += 1
                Task { @MainActor [weak self] in
                    let outcome = await task.value
                    guard let self else { return }
                    if case .failed = outcome, self.bug == "reload-on-fail" {
                        self.reloadCount += 1
                        self.failedReloadViolation = true
                    }
                    switch outcome {
                    case .committed, .reloadRequired:
                        self.lastCompletedClean = true
                    case .superseded, .failed:
                        self.lastCompletedClean = false
                    }
                    self.activeTaskCount -= 1
                    self.checkQuiescent()
                }
                if hadInFlight {
                    completion(makeReply(accepted: true))
                } else {
                    setQuiescentWaiter { [weak self] in
                        guard let self else { return }
                        completion(self.makeReply(accepted: true))
                    }
                }
            } else {
                completion(makeReply(accepted: false))
            }

        case let .selectSubtitle(streamID):
            livePositionMs += 250
            let hadInFlight = gate.hasInFlight
            let task = session.selectSubtitleStream(
                streamID,
                in: item,
                nativeSubtitleTracks: nativeSubtitles,
                serverName: "TestPMS",
                partID: 101,
                isTranscoding: { [weak self] in
                    guard let self else { return false }
                    return self.session.quality.forceTranscode || self.session.isBurningSubtitles || self.session.forceHLSAudioRemux
                },
                persist: { [weak self] selection throws(PlexError) in
                    guard let self else { return }
                    try await self.gate.persist(selection)
                },
                readLiveSnapshot: { [weak self] in
                    LivePlaybackSnapshot(positionMs: self?.livePositionMs ?? 0, autoplay: true)
                },
                onReload: { [weak self] _, _ in
                    guard let self else { return }
                    self.reloadCount += 1
                    self.session.markLoaded(quality: self.session.quality)
                }
            )
            if let task {
                activeTaskCount += 1
                Task { @MainActor [weak self] in
                    let outcome = await task.value
                    guard let self else { return }
                    if case .failed = outcome, self.bug == "reload-on-fail" {
                        self.reloadCount += 1
                        self.failedReloadViolation = true
                    }
                    switch outcome {
                    case .committed, .reloadRequired:
                        self.lastCompletedClean = true
                    case .superseded, .failed:
                        self.lastCompletedClean = false
                    }
                    self.activeTaskCount -= 1
                    self.checkQuiescent()
                }
                if hadInFlight {
                    completion(makeReply(accepted: true))
                } else {
                    setQuiescentWaiter { [weak self] in
                        guard let self else { return }
                        completion(self.makeReply(accepted: true))
                    }
                }
            } else {
                completion(makeReply(accepted: false))
            }

        case let .setQuality(qualityRaw):
            livePositionMs += 250
            let nextQuality = PlaybackQuality(rawValue: qualityRaw) ?? .original
            let hadInFlight = gate.hasInFlight
            let task = session.setQuality(
                nextQuality,
                for: item,
                isVideoPresentation: true,
                serverName: "TestPMS",
                activeItem: { [weak self] in self?.item },
                reconcilePersist: { [weak self] selection throws(PlexError) in
                    guard let self else { return }
                    try await self.gate.persist(selection)
                },
                readLiveSnapshot: { [weak self] in
                    LivePlaybackSnapshot(positionMs: self?.livePositionMs ?? 0, autoplay: true)
                },
                onReload: { [weak self] _, _ in
                    guard let self else { return }
                    self.reloadCount += 1
                    self.session.markLoaded(quality: self.session.quality)
                }
            )
            if let task {
                activeTaskCount += 1
                Task { @MainActor [weak self] in
                    let outcome = await task.value
                    guard let self else { return }
                    if case .reconciliationFailed = outcome, self.bug == "reload-on-fail" {
                        self.reloadCount += 1
                        self.failedReloadViolation = true
                    }
                    switch outcome {
                    case .executed:
                        self.lastCompletedClean = true
                    case .superseded, .reconciliationFailed:
                        self.lastCompletedClean = false
                    }
                    self.activeTaskCount -= 1
                    self.checkQuiescent()
                }
                if hadInFlight {
                    completion(makeReply(accepted: true))
                } else {
                    setQuiescentWaiter { [weak self] in
                        guard let self else { return }
                        completion(self.makeReply(accepted: true))
                    }
                }
            } else {
                completion(makeReply(accepted: false))
            }

        case .retryCurrent:
            livePositionMs += 250
            let hadInFlight = gate.hasInFlight
            let task = session.retryCurrent(
                for: item,
                serverName: "TestPMS",
                activeItem: { [weak self] in self?.item },
                reconcilePersist: { [weak self] selection throws(PlexError) in
                    guard let self else { return }
                    try await self.gate.persist(selection)
                },
                readLiveSnapshot: { [weak self] in
                    LivePlaybackSnapshot(positionMs: self?.livePositionMs ?? 0, autoplay: true)
                },
                onReload: { [weak self] _, _ in
                    guard let self else { return }
                    self.reloadCount += 1
                    self.session.markLoaded(quality: self.session.quality)
                }
            )
            activeTaskCount += 1
            Task { @MainActor [weak self] in
                let outcome = await task.value
                guard let self else { return }
                switch outcome {
                case .executed:
                    self.lastCompletedClean = true
                case .superseded, .reconciliationFailed:
                    self.lastCompletedClean = false
                }
                self.activeTaskCount -= 1
                self.checkQuiescent()
            }
            if hadInFlight {
                completion(makeReply(accepted: true))
            } else {
                setQuiescentWaiter { [weak self] in
                    guard let self else { return }
                    completion(self.makeReply(accepted: true))
                }
            }

        case let .resolvePut(resolution):
            guard gate.hasInFlight else {
                completion(makeReply(accepted: false))
                return
            }
            gate.finishInFlight(resolution)
            setQuiescentWaiter { [weak self] in
                guard let self else { return }
                completion(self.makeReply(accepted: true))
            }

        case let .resetItem(audioID):
            let nextState = TrackSwitchState(selectedAudioID: audioID, selectedSubtitleID: nil)
            session.reset(to: nextState)
            session.markTracksLoaded()
            if !gate.hasInFlight {
                gate.resetServer(to: nextState.streamSelection)
                lastCompletedClean = true
            } else {
                lastCompletedClean = false
            }
            completion(makeReply(accepted: true))
        }
    }

    func makeReply(accepted: Bool) -> TrackHostReply {
        TrackHostReply(
            accepted: accepted,
            generation: session.generation,
            inFlightPut: gate.hasInFlight,
            activeTaskCount: activeTaskCount,
            maxConcurrentPuts: gate.maxConcurrent,
            reloadCount: reloadCount,
            failedReloadViolation: failedReloadViolation,
            committedAudioID: session.committedState.selectedAudioID,
            committedSubtitleID: session.committedState.selectedSubtitleID,
            activeAudioID: session.activeState.selectedAudioID,
            activeSubtitleID: session.activeState.selectedSubtitleID,
            quality: session.quality.rawValue,
            pendingQuality: session.pendingQuality?.rawValue,
            serverPersistenceState: serverPersistenceLabel(),
            serverAudioID: gate.serverSelection.audioStreamID,
            serverSubtitleID: gate.serverSelection.subtitleStreamID
        )
    }

    func makeSnap() -> TrackHostSnap {
        let visible = session.visibleState
        return TrackHostSnap(
            generation: session.generation,
            inFlightPut: gate.hasInFlight,
            activeTaskCount: activeTaskCount,
            maxConcurrentPuts: gate.maxConcurrent,
            reloadCount: reloadCount,
            failedReloadViolation: failedReloadViolation,
            visibleAudioID: visible.selectedAudioID,
            visibleSubtitleID: visible.selectedSubtitleID,
            visiblePendingQuality: visible.pendingQuality?.rawValue,
            pushedVisibleMatches: lastPushedVisible == visible,
            committedAudioID: session.committedState.selectedAudioID,
            committedSubtitleID: session.committedState.selectedSubtitleID,
            activeAudioID: session.activeState.selectedAudioID,
            activeSubtitleID: session.activeState.selectedSubtitleID,
            quality: session.quality.rawValue,
            serverPersistenceState: serverPersistenceLabel(),
            persistedAudioID: session.persistedSelection?.audioStreamID,
            persistedSubtitleID: session.persistedSelection?.subtitleStreamID,
            serverAudioID: gate.serverSelection.audioStreamID,
            serverSubtitleID: gate.serverSelection.subtitleStreamID,
            lastCompletedClean: lastCompletedClean
        )
    }

    func drainAndClose(completion: @escaping @Sendable () -> Void) {
        func step() {
            if gate.hasInFlight {
                gate.finishInFlight(.ok)
                setQuiescentWaiter {
                    step()
                }
            } else if activeTaskCount > 0 {
                setQuiescentWaiter {
                    step()
                }
            } else {
                completion()
            }
        }
        step()
    }

    private func serverPersistenceLabel() -> String {
        switch session.serverPersistence {
        case .confirmed: "confirmed"
        case .unknown: "unknown"
        }
    }
}

final class PlayerTrackSessionHost: TearHostApp, @unchecked Sendable {
    typealias Action = TrackHostAction
    typealias Reply = TrackHostReply
    typealias Snap = TrackHostSnap

    private let driver: PlayerTrackSessionDriver

    init(ctx: HostCtx) throws {
        let box = SyncBox<Result<PlayerTrackSessionDriver, Error>>()
        let sem = DispatchSemaphore(value: 0)
        let bug = ctx.bug
        DispatchQueue.main.async {
            box.value = MainActor.assumeIsolated {
                Result { try PlayerTrackSessionDriver(bug: bug) }
            }
            sem.signal()
        }
        sem.wait()
        guard let outcome = box.value else {
            throw HostError("failed to initialize PlayerTrackSessionDriver")
        }
        self.driver = try outcome.get()
    }

    func act(_ action: TrackHostAction, ctx: HostCtx) throws -> TrackHostReply {
        let box = SyncBox<TrackHostReply>()
        let sem = DispatchSemaphore(value: 0)
        let driver = self.driver
        DispatchQueue.main.async {
            MainActor.assumeIsolated {
                driver.perform(action) { reply in
                    box.value = reply
                    sem.signal()
                }
            }
        }
        sem.wait()
        guard let reply = box.value else {
            throw HostError("PlayerTrackSessionHost produced no reply")
        }
        return reply
    }

    func observe(ctx: HostCtx) -> TrackHostSnap? {
        let box = SyncBox<TrackHostSnap>()
        let sem = DispatchSemaphore(value: 0)
        let driver = self.driver
        DispatchQueue.main.async {
            box.value = MainActor.assumeIsolated { driver.makeSnap() }
            sem.signal()
        }
        sem.wait()
        return box.value
    }

    func close(ctx: HostCtx) throws {
        let sem = DispatchSemaphore(value: 0)
        let driver = self.driver
        DispatchQueue.main.async {
            MainActor.assumeIsolated {
                driver.drainAndClose {
                    sem.signal()
                }
            }
        }
        sem.wait()
    }

    func hasInFlightPut() -> Bool {
        let box = SyncBox<Bool>()
        let sem = DispatchSemaphore(value: 0)
        let driver = self.driver
        DispatchQueue.main.async {
            box.value = MainActor.assumeIsolated { driver.gate.hasInFlight }
            sem.signal()
        }
        sem.wait()
        return box.value ?? false
    }
}

struct TrackSessionOracleState: Sendable, Equatable, Encodable {
    var lastGeneration: UInt64 = 0
    var sawInFlight = false
    var sawFailure = false
    var resetOccurredWhileInFlight = false
}

struct PlayerTrackSessionTest: TearTest {
    typealias State = TrackSessionOracleState
    typealias Action = TrackHostAction

    static let plantedBug = "reload-on-fail"

    func info() -> TestInfo {
        TestInfo(
            id: "player-track-session",
            description: "REAL MultiplexCore.PlayerTrackSession + TrackSwitchCoordinator serialization, rollback, barrier reconciliation, and visible picker consistency",
            maxSteps: 16,
            bug: Self.plantedBug,
            hosts: ["player"]
        )
    }

    func hosts() -> [String: AnyTearHost] {
        ["player": AnyTearHost(PlayerTrackSessionHost.self)]
    }

    func state() -> TrackSessionOracleState {
        TrackSessionOracleState()
    }

    func choices(_ w: World<TrackSessionOracleState>) -> [Choice<TrackHostAction>] {
        let host = w.app("player", PlayerTrackSessionHost.self)
        var out: [Choice<TrackHostAction>] = [
            .generated(
                name: "selectAudio",
                gen: g.object([
                    "selectAudio": g.object(["streamID": g.element([1, 2, 3])]),
                ]),
                weight: 3
            ),
            .generated(
                name: "selectSubtitle",
                gen: g.object([
                    "selectSubtitle": g.object(["streamID": g.option(g.element([10, 11, 12]))]),
                ]),
                weight: 3
            ),
            .generated(
                name: "setQuality",
                gen: g.object([
                    "setQuality": g.object(["quality": g.element(["original", "p1080", "p720", "p480"])]),
                ]),
                weight: 2
            ),
            .exact(.retryCurrent, weight: 1),
            .generated(
                name: "resetItem",
                gen: g.object([
                    "resetItem": g.object(["audioID": g.element([1, 2])]),
                ]),
                weight: 1
            ),
        ]

        if host.hasInFlightPut() {
            out.append(.exact(.resolvePut(resolution: .ok), weight: 5))
            out.append(.exact(.resolvePut(resolution: .failNotApplied), weight: 3))
            out.append(.exact(.resolvePut(resolution: .failAppliedAmbiguous), weight: 2))
        }
        return out
    }

    func act(_ w: inout World<TrackSessionOracleState>, _ action: TrackHostAction) throws {
        if case .resetItem = action {
            if w.app("player", PlayerTrackSessionHost.self).hasInFlightPut() {
                w.state.resetOccurredWhileInFlight = true
            } else {
                w.state.resetOccurredWhileInFlight = false
            }
        }
        if case let .resolvePut(res) = action, res != .ok {
            w.state.sawFailure = true
        }
        _ = w.send("player", action)
    }

    func reply(_ w: inout World<TrackSessionOracleState>, _ sent: Sent, _ replyJSON: TearHost.JSONValue) throws {
        let reply = try decodeJSON(replyJSON, as: TrackHostReply.self)
        try TearHost.assert(
            reply.generation >= w.state.lastGeneration,
            "generation-monotonic",
            "generation regressed from \(w.state.lastGeneration) to \(reply.generation)"
        )
        try TearHost.assert(
            reply.maxConcurrentPuts <= 1,
            "strict-put-serialization",
            "detected \(reply.maxConcurrentPuts) concurrent PUTs to PMS"
        )
        try TearHost.assert(
            !reply.failedReloadViolation,
            "zero-reload-on-failure",
            "failed track switch or barrier reconciliation triggered a stream reload"
        )
        if reply.inFlightPut {
            w.state.sawInFlight = true
        }
        w.state.lastGeneration = reply.generation
    }

    func check(_ w: World<TrackSessionOracleState>) throws {
        guard let snapJSON = w.snapshot("player") else {
            throw TestFailure.assert("snapshot-present", "missing player snapshot")
        }
        let snap = try decodeJSON(snapJSON, as: TrackHostSnap.self)

        // 1. Strict serialization: PMS NEVER sees overlapping PUTs.
        try TearHost.assert(
            snap.maxConcurrentPuts <= 1,
            "strict-put-serialization",
            "maxConcurrentPuts=\(snap.maxConcurrentPuts)"
        )

        // 2. Observer push consistency: onVisibleStateChanged ALWAYS agrees with visibleState.
        try TearHost.assert(
            snap.pushedVisibleMatches,
            "visible-observer-in-sync",
            "pushed visibleState diverged from session.visibleState"
        )

        // 3. Visible state directly reflects activeState.
        try expect(snap.visibleAudioID, "visible-audio-matches-active").toEqual(snap.activeAudioID)
        try expect(snap.visibleSubtitleID, "visible-subtitle-matches-active").toEqual(snap.activeSubtitleID)

        // 4. Zero reloads on failure.
        try TearHost.assert(
            !snap.failedReloadViolation,
            "zero-reload-on-failure",
            "a failed persist or barrier reconciliation triggered a reload"
        )

        // 5. At idle (no in-flight PUT and no active tasks), activeState == committedState and pendingQuality == nil.
        if !snap.inFlightPut && snap.activeTaskCount == 0 {
            try expect(snap.activeAudioID, "idle-no-stale-audio").toEqual(snap.committedAudioID)
            try expect(snap.activeSubtitleID, "idle-no-stale-subtitle").toEqual(snap.committedSubtitleID)
            try expect(snap.visiblePendingQuality, "idle-no-pending-quality").toEqual(nil)

            // Whenever the coordinator claims `.confirmed(persisted)` (and no cross-item reset happened mid-PUT),
            // its tracked `persistedSelection` MUST match PMS's actual server selection — zero untracked drift!
            if snap.serverPersistenceState == "confirmed", !w.state.resetOccurredWhileInFlight {
                try expect(snap.serverAudioID, "pms-audio-matches-tracked-persistence").toEqual(snap.persistedAudioID)
                try expect(snap.serverSubtitleID, "pms-subtitle-matches-tracked-persistence").toEqual(snap.persistedSubtitleID)
                // And whenever the last operation completed cleanly (committed switch or executed barrier),
                // committedState MUST also agree with PMS!
                if snap.lastCompletedClean {
                    try expect(snap.serverAudioID, "pms-audio-agrees-after-commit").toEqual(snap.committedAudioID)
                    try expect(snap.serverSubtitleID, "pms-subtitle-agrees-after-commit").toEqual(snap.committedSubtitleID ?? 0)
                }
            }
            w.collect("state:idle")
        } else {
            w.collect("state:in_flight")
        }

        if snap.serverPersistenceState == "unknown" {
            w.collect("persistence:unknown")
        } else {
            w.collect("persistence:confirmed")
        }
    }
}
