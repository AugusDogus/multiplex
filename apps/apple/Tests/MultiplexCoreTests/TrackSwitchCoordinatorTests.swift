import Foundation
@testable import MultiplexCore
import Testing

/// Controlled gate to coordinate deterministic async interleavings without real sleeps.
private actor PersistGate {
    struct Completion: Sendable {
        let result: Result<Void, PlexError>
        let appliedOnServer: Bool
    }

    struct Entry {
        let selection: TrackStreamSelection
        let continuation: CheckedContinuation<Completion, Never>
    }

    private var activeCount = 0
    private(set) var maxConcurrent = 0
    private(set) var received: [TrackStreamSelection] = []
    /// Simulates PMS's persisted stream pair (updated when a PUT lands on the server).
    private(set) var serverSelection: TrackStreamSelection?
    private var pending: [Entry] = []
    private var entryWaiters: [(count: Int, continuation: CheckedContinuation<Void, Never>)] = []

    init(initialServerSelection: TrackStreamSelection? = nil) {
        self.serverSelection = initialServerSelection
    }

    func call(_ selection: TrackStreamSelection) async throws(PlexError) {
        activeCount += 1
        maxConcurrent = max(maxConcurrent, activeCount)
        received.append(selection)
        let completion = await withCheckedContinuation { continuation in
            pending.append(Entry(selection: selection, continuation: continuation))
            flushWaiters()
        }
        activeCount -= 1
        if completion.appliedOnServer {
            var next = serverSelection ?? TrackStreamSelection()
            next.merge(selection)
            serverSelection = next
        }
        switch completion.result {
        case .success:
            return
        case let .failure(error):
            throw error
        }
    }

    func waitForReceivedCount(_ count: Int) async {
        if received.count >= count { return }
        await withCheckedContinuation { continuation in
            entryWaiters.append((count: count, continuation: continuation))
        }
    }

    func finishNext(
        with result: Result<Void, PlexError> = .success(()),
        appliedOnServer: Bool? = nil
    ) {
        precondition(!pending.isEmpty, "No pending persist call to finish")
        let next = pending.removeFirst()
        let didApply: Bool = if let appliedOnServer {
            appliedOnServer
        } else if case .success = result {
            true
        } else {
            false
        }
        next.continuation.resume(returning: Completion(result: result, appliedOnServer: didApply))
    }

    private func flushWaiters() {
        var remaining: [(count: Int, continuation: CheckedContinuation<Void, Never>)] = []
        for waiter in entryWaiters {
            if received.count >= waiter.count {
                waiter.continuation.resume()
            } else {
                remaining.append(waiter)
            }
        }
        entryWaiters = remaining
    }
}

@MainActor
@Suite struct TrackSwitchCoordinatorTests {
    @Test func serializesOverlappingSwitchesAndSkipsSupersededQueuedCalls() async {
        let initial = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: nil)
        let coordinator = TrackSwitchCoordinator(initialState: initial)
        let gate = PersistGate()
        var reloadCount = 0

        let pgs10 = TrackSwitchState(
            selectedAudioID: 1,
            selectedSubtitleID: 10,
            isBurningSubtitles: true,
            subtitleDeliveryMode: .burn
        )
        let pgs11 = TrackSwitchState(
            selectedAudioID: 1,
            selectedSubtitleID: 11,
            isBurningSubtitles: true,
            subtitleDeliveryMode: .burn
        )
        let subsOff = TrackSwitchState(
            selectedAudioID: 1,
            selectedSubtitleID: nil,
            isBurningSubtitles: false,
            subtitleDeliveryMode: nil
        )

        // 1. Start PGS 10 and wait until its PUT is actively in flight on PMS.
        let t1 = coordinator.submit(
            selection: TrackStreamSelection(subtitleStreamID: 10),
            proposedState: pgs10,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: {
                reloadCount += 1
                return LivePlaybackSnapshot(positionMs: 12_000, autoplay: true)
            }
        )
        await gate.waitForReceivedCount(1)

        // 2. While PGS 10 is in flight, user rapidly selects PGS 11 then Off.
        let t2 = coordinator.submit(
            selection: TrackStreamSelection(subtitleStreamID: 11),
            proposedState: pgs11,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: {
                reloadCount += 1
                return LivePlaybackSnapshot(positionMs: 12_500, autoplay: true)
            }
        )
        let t3 = coordinator.submit(
            selection: TrackStreamSelection(subtitleStreamID: 0),
            proposedState: subsOff,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: {
                reloadCount += 1
                return LivePlaybackSnapshot(positionMs: 13_000, autoplay: true)
            }
        )

        // While t1 is still open, neither t2 nor t3 may hit PMS.
        #expect(await gate.received == [TrackStreamSelection(subtitleStreamID: 10)])
        #expect(await gate.maxConcurrent == 1)

        // Release t1 -> t1 is superseded, t2 is skipped BEFORE hitting PMS, t3 issues PUT(0).
        await gate.finishNext(with: .success(()))
        await gate.waitForReceivedCount(2)
        await gate.finishNext(with: .success(()))

        let o1 = await t1.value
        let o2 = await t2.value
        let o3 = await t3.value

        #expect(o1 == .superseded)
        #expect(o2 == .superseded)
        #expect(o3 == .committed(state: subsOff))
        // PGS 11 never hit PMS; requests stayed strictly serialized (maxConcurrent == 1).
        #expect(await gate.received == [
            TrackStreamSelection(subtitleStreamID: 10),
            TrackStreamSelection(subtitleStreamID: 0),
        ])
        #expect(await gate.maxConcurrent == 1)
        // Because PGS 10 never committed/reloaded, returning to Off requires zero reloads.
        #expect(reloadCount == 0)
        #expect(coordinator.committedState == subsOff)
        #expect(coordinator.activeState == subsOff)
    }

    @Test func failedPersistRollsBackAllTrackFlagsWithZeroReload() async {
        let initial = TrackSwitchState(
            selectedAudioID: 1,
            selectedSubtitleID: 20,
            isBurningSubtitles: false,
            subtitleDeliveryMode: nil,
            forceHLSAudioRemux: false
        )
        let coordinator = TrackSwitchCoordinator(initialState: initial)
        let gate = PersistGate()
        var snapshotReads = 0
        let serverError = PlexError.httpStatus(
            operation: "Select media streams for part 55",
            url: "https://server.plex.direct/library/parts/55",
            status: 503
        )

        let burnProposal = TrackSwitchState(
            selectedAudioID: 1,
            selectedSubtitleID: 10,
            isBurningSubtitles: true,
            subtitleDeliveryMode: .burn,
            forceHLSAudioRemux: false
        )
        let task = coordinator.submit(
            selection: TrackStreamSelection(subtitleStreamID: 10),
            proposedState: burnProposal,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: {
                snapshotReads += 1
                return LivePlaybackSnapshot(positionMs: 30_000, autoplay: true)
            }
        )

        // Optimistic activeState reflects the pending pick while committedState stays intact.
        #expect(coordinator.activeState == burnProposal)
        #expect(coordinator.committedState == initial)

        await gate.waitForReceivedCount(1)
        await gate.finishNext(with: .failure(serverError))

        let outcome = await task.value
        #expect(outcome == .failed(rolledBackTo: initial, error: serverError, restoreError: nil))
        #expect(snapshotReads == 0)
        #expect(coordinator.activeState == initial)
        #expect(coordinator.committedState == initial)

        // Retrying after rollback succeeds and reloads cleanly.
        let retry = coordinator.submit(
            selection: TrackStreamSelection(subtitleStreamID: 10),
            proposedState: burnProposal,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: {
                snapshotReads += 1
                return LivePlaybackSnapshot(positionMs: 35_000, autoplay: true)
            }
        )
        await gate.waitForReceivedCount(2)
        await gate.finishNext(with: .success(()))

        let retryOutcome = await retry.value
        #expect(retryOutcome == .reloadRequired(
            state: burnProposal,
            snapshot: LivePlaybackSnapshot(positionMs: 35_000, autoplay: true)
        ))
        #expect(snapshotReads == 1)
        #expect(coordinator.committedState == burnProposal)
    }

    @Test func capturesLivePositionAndAutoplayAfterPersistCompletes() async {
        @MainActor
        final class LivePlaybackProbe {
            var positionMs: UInt64 = 10_000
            var autoplay = true
        }

        let initial = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: nil)
        let coordinator = TrackSwitchCoordinator(initialState: initial)
        let gate = PersistGate()
        let probe = LivePlaybackProbe()

        let remuxProposal = TrackSwitchState(
            selectedAudioID: 3,
            selectedSubtitleID: nil,
            isBurningSubtitles: false,
            subtitleDeliveryMode: nil,
            forceHLSAudioRemux: true
        )

        let task = coordinator.submit(
            selection: TrackStreamSelection(audioStreamID: 3),
            proposedState: remuxProposal,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: {
                LivePlaybackSnapshot(positionMs: probe.positionMs, autoplay: probe.autoplay)
            }
        )

        await gate.waitForReceivedCount(1)

        // Playback advances by 2.4s and the user pauses while selectStreams is in flight.
        probe.positionMs = 12_400
        probe.autoplay = false

        await gate.finishNext(with: .success(()))

        let outcome = await task.value
        #expect(outcome == .reloadRequired(
            state: remuxProposal,
            snapshot: LivePlaybackSnapshot(positionMs: 12_400, autoplay: false)
        ))
    }

    @Test func contextInvalidationAfterPersistPreventsStaleReloadOrCommit() async {
        @MainActor
        final class ContextFlag {
            var valid = true
            var snapshotReads = 0
        }

        let initial = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: nil)
        let coordinator = TrackSwitchCoordinator(initialState: initial)
        let gate = PersistGate()
        let flag = ContextFlag()

        let burnProposal = TrackSwitchState(
            selectedAudioID: 1,
            selectedSubtitleID: 10,
            isBurningSubtitles: true,
            subtitleDeliveryMode: .burn
        )

        let task = coordinator.submit(
            selection: TrackStreamSelection(subtitleStreamID: 10),
            proposedState: burnProposal,
            isContextValid: { flag.valid },
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: {
                flag.snapshotReads += 1
                return LivePlaybackSnapshot(positionMs: 8_000, autoplay: true)
            }
        )
        await gate.waitForReceivedCount(1)

        flag.valid = false
        await gate.finishNext(with: .success(()))

        #expect(await task.value == .superseded)
        #expect(flag.snapshotReads == 0)
        #expect(coordinator.committedState == initial)
    }

    @Test func coalescesRapidAudioAndSubtitleSwitchesIntoSingleReload() async {
        let initial = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: nil)
        let coordinator = TrackSwitchCoordinator(initialState: initial)
        let gate = PersistGate()

        let audioProposal = TrackSwitchState(
            selectedAudioID: 2,
            selectedSubtitleID: nil,
            isBurningSubtitles: false,
            subtitleDeliveryMode: nil,
            forceHLSAudioRemux: true
        )
        let combinedProposal = TrackSwitchState(
            selectedAudioID: 2,
            selectedSubtitleID: 10,
            isBurningSubtitles: true,
            subtitleDeliveryMode: .burn,
            forceHLSAudioRemux: true
        )

        let t1 = coordinator.submit(
            selection: TrackStreamSelection(audioStreamID: 2),
            proposedState: audioProposal,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 40_000, autoplay: true) }
        )
        await gate.waitForReceivedCount(1)

        let t2 = coordinator.submit(
            selection: TrackStreamSelection(subtitleStreamID: 10),
            proposedState: combinedProposal,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 41_500, autoplay: true) }
        )

        await gate.finishNext(with: .success(()))
        await gate.waitForReceivedCount(2)
        await gate.finishNext(with: .success(()))

        #expect(await t1.value == .superseded)
        #expect(await t2.value == .reloadRequired(
            state: combinedProposal,
            snapshot: LivePlaybackSnapshot(positionMs: 41_500, autoplay: true)
        ))
        // Second call sent both coalesced stream IDs after the first finished.
        #expect(await gate.received == [
            TrackStreamSelection(audioStreamID: 2),
            TrackStreamSelection(audioStreamID: 2, subtitleStreamID: 10),
        ])
    }

    @Test func resetSupersedesInFlightSwitchWithoutMutatingNewSession() async {
        let initial = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: nil)
        let coordinator = TrackSwitchCoordinator(initialState: initial)
        let gate = PersistGate()

        let burnProposal = TrackSwitchState(
            selectedAudioID: 1,
            selectedSubtitleID: 10,
            isBurningSubtitles: true,
            subtitleDeliveryMode: .burn
        )

        let inFlight = coordinator.submit(
            selection: TrackStreamSelection(subtitleStreamID: 10),
            proposedState: burnProposal,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 5_000, autoplay: true) }
        )
        await gate.waitForReceivedCount(1)

        let nextItemState = TrackSwitchState(selectedAudioID: 99, selectedSubtitleID: nil)
        coordinator.reset(to: nextItemState)

        await gate.finishNext(with: .success(()))
        #expect(await inFlight.value == .superseded)
        #expect(coordinator.committedState == nextItemState)
        #expect(coordinator.activeState == nextItemState)
    }

    @Test func requiresReloadCoversBurnRemuxAndActiveTranscodeTransitions() {
        let direct = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: nil)
        let directAudio2 = TrackSwitchState(selectedAudioID: 2, selectedSubtitleID: nil)
        let directSidecar = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: 20)
        let burn10 = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: 10, isBurningSubtitles: true, subtitleDeliveryMode: .burn)
        let burn11 = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: 11, isBurningSubtitles: true, subtitleDeliveryMode: .burn)
        let remux3 = TrackSwitchState(selectedAudioID: 3, selectedSubtitleID: nil, forceHLSAudioRemux: true)
        let remux4 = TrackSwitchState(selectedAudioID: 4, selectedSubtitleID: nil, forceHLSAudioRemux: true)

        #expect(!TrackSwitchCoordinator.requiresReload(from: direct, to: directAudio2, isTranscoding: false))
        #expect(TrackSwitchCoordinator.requiresReload(from: direct, to: directAudio2, isTranscoding: true))
        #expect(!TrackSwitchCoordinator.requiresReload(from: direct, to: directSidecar, isTranscoding: true))
        #expect(TrackSwitchCoordinator.requiresReload(from: direct, to: burn10))
        #expect(TrackSwitchCoordinator.requiresReload(from: burn10, to: burn11))
        #expect(TrackSwitchCoordinator.requiresReload(from: burn10, to: direct))
        #expect(!TrackSwitchCoordinator.requiresReload(from: burn10, to: burn10))
        #expect(TrackSwitchCoordinator.requiresReload(from: direct, to: remux3))
        #expect(TrackSwitchCoordinator.requiresReload(from: remux3, to: remux4))
        #expect(TrackSwitchCoordinator.requiresReload(from: remux3, to: direct))
    }

    @Test func barrierWaitsForInFlightPutSkipsQueuedSwitchesAndChainsSubsequentSwitches() async {
        @MainActor
        final class BarrierProbe {
            var positionMs: UInt64 = 15_000
            var autoplay = true
            var putFinished = false
            var executedBeforePutFinished = false
            var events: [String] = []
        }

        let movText = MediaStream(id: 20, streamType: 3, codec: "mov_text", language: "English")
        let initial = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: movText.id)
        let coordinator = TrackSwitchCoordinator(initialState: initial)
        let gate = PersistGate(initialServerSelection: initial.streamSelection)
        let probe = BarrierProbe()

        let inFlightProposal = TrackSwitchState(
            selectedAudioID: 1,
            selectedSubtitleID: 10,
            isBurningSubtitles: true,
            subtitleDeliveryMode: .burn
        )
        let queuedProposal = TrackSwitchState(
            selectedAudioID: 1,
            selectedSubtitleID: 11,
            isBurningSubtitles: true,
            subtitleDeliveryMode: .burn
        )

        // 1. Start t1 (full stream pair) and wait until its PUT is actively in flight on PMS.
        let t1 = coordinator.submit(
            selection: inFlightProposal.streamSelection,
            proposedState: inFlightProposal,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: probe.positionMs, autoplay: probe.autoplay) },
            onComplete: { outcome in
                probe.events.append("t1:\(outcome == .superseded ? "superseded" : "other")")
            }
        )
        await gate.waitForReceivedCount(1)

        // 2. Queue t2 behind t1, then call setQuality(.p720) barrier while t1 is still open.
        let t2 = coordinator.submit(
            selection: queuedProposal.streamSelection,
            proposedState: queuedProposal,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: probe.positionMs, autoplay: probe.autoplay) },
            onComplete: { outcome in
                probe.events.append("t2:\(outcome == .superseded ? "superseded" : "other")")
            }
        )

        let barrier = coordinator.enqueueBarrier(
            transformState: { committed in
                var updated = committed
                let mode = PlaybackPlanner.effectiveSubtitleMode(
                    for: movText,
                    quality: .p720,
                    forceHLSAudioRemux: committed.forceHLSAudioRemux,
                    nativeTrackMatched: true
                )
                updated.subtitleDeliveryMode = mode
                updated.isBurningSubtitles = (mode == .burn)
                return updated
            },
            reconcilePersist: { selection throws(PlexError) in
                try await gate.call(selection)
            },
            readLiveSnapshot: {
                if !probe.putFinished {
                    probe.executedBeforePutFinished = true
                }
                return LivePlaybackSnapshot(positionMs: probe.positionMs, autoplay: probe.autoplay)
            },
            onComplete: { outcome in
                if case .executed = outcome {
                    probe.events.append("barrier:executed")
                } else {
                    probe.events.append("barrier:superseded")
                }
            }
        )

        // Yield to confirm the barrier does NOT start before t1's PUT completes.
        await Task.yield()
        #expect(!probe.executedBeforePutFinished)
        #expect(probe.events.isEmpty)
        #expect(await gate.received == [TrackStreamSelection(audioStreamID: 1, subtitleStreamID: 10)])

        // Playback advances while waiting for the in-flight PUT to finish.
        probe.positionMs = 18_750
        probe.autoplay = false
        probe.putFinished = true
        // Release t1 -> t1 succeeds on PMS (drifting PMS to sub 10), then barrier reconciles PMS back to (1, 20)!
        await gate.finishNext(with: .success(()))
        await gate.waitForReceivedCount(2)
        await gate.finishNext(with: .success(()))

        let o1 = await t1.value
        let o2 = await t2.value
        let barrierOutcome = await barrier.value

        let expectedBurnState = TrackSwitchState(
            selectedAudioID: 1,
            selectedSubtitleID: movText.id,
            isBurningSubtitles: true,
            subtitleDeliveryMode: .burn
        )
        #expect(o1 == .superseded)
        #expect(o2 == .superseded)
        #expect(barrierOutcome == .executed(
            state: expectedBurnState,
            snapshot: LivePlaybackSnapshot(positionMs: 18_750, autoplay: false)
        ))
        #expect(!probe.executedBeforePutFinished)
        #expect(probe.events == ["t1:superseded", "t2:superseded", "barrier:executed"])
        #expect(coordinator.committedState == expectedBurnState)
        #expect(coordinator.activeState == expectedBurnState)
        // Both coordinator committedState and PMS's final persisted stream pair match with ZERO divergence!
        #expect(coordinator.persistedSelection == expectedBurnState.streamSelection)
        #expect(await gate.serverSelection == expectedBurnState.streamSelection)

        // 3. Subsequent track switch chains strictly after the barrier with zero concurrent PUTs.
        let subsOff = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: nil)
        let t3 = coordinator.submit(
            selection: subsOff.streamSelection,
            proposedState: subsOff,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 19_000, autoplay: false) }
        )
        await gate.waitForReceivedCount(3)
        await gate.finishNext(with: .success(()))

        #expect(await t3.value == .reloadRequired(
            state: subsOff,
            snapshot: LivePlaybackSnapshot(positionMs: 19_000, autoplay: false)
        ))
        #expect(await gate.received == [
            TrackStreamSelection(audioStreamID: 1, subtitleStreamID: 10),
            TrackStreamSelection(audioStreamID: 1, subtitleStreamID: 20),
            TrackStreamSelection(audioStreamID: 1, subtitleStreamID: 0),
        ])
        #expect(await gate.serverSelection == subsOff.streamSelection)
        #expect(coordinator.persistedSelection == subsOff.streamSelection)
        #expect(await gate.maxConcurrent == 1)
    }

    @Test func barrierMakesZeroExtraNetworkCallsWhenNoSupersededPutDriftedServer() async {
        let initial = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: 20)
        let coordinator = TrackSwitchCoordinator(initialState: initial)
        let gate = PersistGate(initialServerSelection: initial.streamSelection)

        // Quality barrier without any prior drifted PUT must not touch PMS.
        let b1 = coordinator.enqueueBarrier(
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 5_000, autoplay: true) }
        )
        #expect(await b1.value == .executed(
            state: initial,
            snapshot: LivePlaybackSnapshot(positionMs: 5_000, autoplay: true)
        ))
        #expect(await gate.received.isEmpty)

        // Normal committed switch followed by barrier: persistedSelection == committedState.streamSelection -> zero extra calls.
        let sub10 = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: 10, isBurningSubtitles: true, subtitleDeliveryMode: .burn)
        let t1 = coordinator.submit(
            selection: sub10.streamSelection,
            proposedState: sub10,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 6_000, autoplay: true) }
        )
        await gate.waitForReceivedCount(1)
        await gate.finishNext(with: .success(()))
        _ = await t1.value

        let b2 = coordinator.enqueueBarrier(
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 7_000, autoplay: true) }
        )
        #expect(await b2.value == .executed(
            state: sub10,
            snapshot: LivePlaybackSnapshot(positionMs: 7_000, autoplay: true)
        ))
        #expect(await gate.received == [sub10.streamSelection])
        #expect(await gate.serverSelection == coordinator.committedState.streamSelection)
    }

    @Test func failedSaveAfterSupersededWriteReconcilesServerBackToCommittedPair() async {
        let initial = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: 20)
        let coordinator = TrackSwitchCoordinator(initialState: initial)
        let gate = PersistGate(initialServerSelection: initial.streamSelection)
        let serverError = PlexError.httpStatus(
            operation: "Select media streams for part 77",
            url: "https://server.plex.direct/library/parts/77",
            status: 503
        )

        let sub10 = TrackSwitchState(
            selectedAudioID: 1,
            selectedSubtitleID: 10,
            isBurningSubtitles: true,
            subtitleDeliveryMode: .burn
        )
        let sub11 = TrackSwitchState(
            selectedAudioID: 1,
            selectedSubtitleID: 11,
            isBurningSubtitles: true,
            subtitleDeliveryMode: .burn
        )

        // 1. User picks subtitle 10; its PUT hits PMS.
        let t1 = coordinator.submit(
            selection: sub10.streamSelection,
            proposedState: sub10,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 12_000, autoplay: true) }
        )
        await gate.waitForReceivedCount(1)

        // 2. While t1 is in flight, user picks subtitle 11 (superseding t1).
        let t2 = coordinator.submit(
            selection: sub11.streamSelection,
            proposedState: sub11,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 12_500, autoplay: true) }
        )

        // 3. t1 succeeds on PMS (drifting PMS to sub 10), then t2 fails with 503.
        await gate.finishNext(with: .success(()))
        await gate.waitForReceivedCount(2)
        await gate.finishNext(with: .failure(serverError))

        // 4. Coordinator must issue a compensating PUT restoring committedState (audio 1, sub 20) BEFORE rolling back!
        await gate.waitForReceivedCount(3)
        await gate.finishNext(with: .success(()))

        #expect(await t1.value == .superseded)
        #expect(await t2.value == .failed(rolledBackTo: initial, error: serverError, restoreError: nil))
        #expect(coordinator.committedState == initial)
        #expect(coordinator.activeState == initial)
        #expect(coordinator.persistedSelection == initial.streamSelection)
        #expect(await gate.serverSelection == initial.streamSelection)
        #expect(await gate.received == [
            TrackStreamSelection(audioStreamID: 1, subtitleStreamID: 10),
            TrackStreamSelection(audioStreamID: 1, subtitleStreamID: 11),
            TrackStreamSelection(audioStreamID: 1, subtitleStreamID: 20),
        ])
        #expect(await gate.maxConcurrent == 1)
    }

    @Test func resetIsolatesPersistedSelectionAcrossItems() async {
        let itemA = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: 20)
        let coordinator = TrackSwitchCoordinator(initialState: itemA)
        let gate = PersistGate(initialServerSelection: itemA.streamSelection)

        let itemASwitch = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: 10, isBurningSubtitles: true, subtitleDeliveryMode: .burn)
        let t1 = coordinator.submit(
            selection: itemASwitch.streamSelection,
            proposedState: itemASwitch,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 2_000, autoplay: true) }
        )
        await gate.waitForReceivedCount(1)

        // Switch to Item B while Item A's PUT is still in flight.
        let itemB = TrackSwitchState(selectedAudioID: 50, selectedSubtitleID: nil)
        coordinator.reset(to: itemB)

        // Item A's PUT completes after reset -> must NOT pollute Item B's serverPersistence.
        await gate.finishNext(with: .success(()))
        #expect(await t1.value == .superseded)
        #expect(coordinator.serverPersistence == .confirmed(itemB.streamSelection))
        #expect(coordinator.persistedSelection == itemB.streamSelection)

        // A barrier on Item B must NOT issue a bogus reconcile PUT.
        let barrierB = coordinator.enqueueBarrier(
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 1_000, autoplay: true) }
        )
        #expect(await barrierB.value == .executed(
            state: itemB,
            snapshot: LivePlaybackSnapshot(positionMs: 1_000, autoplay: true)
        ))
        #expect(await gate.received == [itemASwitch.streamSelection])
    }

    @Test func resetKeepsTailTaskChainedSoSubsequentSwitchNeverOverlapsInFlightPut() async {
        let initial = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: nil)
        let coordinator = TrackSwitchCoordinator(initialState: initial)
        let gate = PersistGate()

        let firstProposal = TrackSwitchState(
            selectedAudioID: 1,
            selectedSubtitleID: 10,
            isBurningSubtitles: true,
            subtitleDeliveryMode: .burn
        )
        let t1 = coordinator.submit(
            selection: TrackStreamSelection(subtitleStreamID: 10),
            proposedState: firstProposal,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 5_000, autoplay: true) }
        )
        await gate.waitForReceivedCount(1)

        // Reset for a new item while t1 is STILL in flight, then immediately submit a new switch.
        let nextItemInitial = TrackSwitchState(selectedAudioID: 50, selectedSubtitleID: nil)
        coordinator.reset(to: nextItemInitial)

        let secondProposal = TrackSwitchState(selectedAudioID: 51, selectedSubtitleID: nil)
        let t2 = coordinator.submit(
            selection: TrackStreamSelection(audioStreamID: 51),
            proposedState: secondProposal,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 1_000, autoplay: true) }
        )

        // While t1 is open, t2 MUST NOT issue a concurrent PUT.
        await Task.yield()
        #expect(await gate.received == [TrackStreamSelection(subtitleStreamID: 10)])
        #expect(await gate.maxConcurrent == 1)

        // Releasing t1 drains it as superseded, then t2 executes strictly sequentially.
        await gate.finishNext(with: .success(()))
        await gate.waitForReceivedCount(2)
        await gate.finishNext(with: .success(()))

        #expect(await t1.value == .superseded)
        #expect(await t2.value == .committed(state: secondProposal))
        #expect(await gate.received == [
            TrackStreamSelection(subtitleStreamID: 10),
            TrackStreamSelection(audioStreamID: 51),
        ])
        #expect(await gate.maxConcurrent == 1)
        #expect(coordinator.committedState == secondProposal)
    }

    @Test func subsequentSwitchBehindPendingBarrierChainsStrictlyAfterInFlightPut() async {
        let initial = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: nil)
        let coordinator = TrackSwitchCoordinator(initialState: initial)
        let gate = PersistGate()

        let t1 = coordinator.submit(
            selection: TrackStreamSelection(subtitleStreamID: 10),
            proposedState: TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: 10, isBurningSubtitles: true, subtitleDeliveryMode: .burn),
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 10_000, autoplay: true) }
        )
        await gate.waitForReceivedCount(1)

        // User taps 720p (barrier) and immediately taps Subtitles Off (t2) while t1 is still in flight.
        let barrier = coordinator.enqueueBarrier(
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 10_500, autoplay: true) }
        )
        let offState = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: nil)
        let t2 = coordinator.submit(
            selection: TrackStreamSelection(subtitleStreamID: 0),
            proposedState: offState,
            forceReload: { true },
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 11_000, autoplay: true) }
        )

        await Task.yield()
        #expect(await gate.received == [TrackStreamSelection(subtitleStreamID: 10)])
        #expect(await gate.maxConcurrent == 1)

        await gate.finishNext(with: .success(()))
        await gate.waitForReceivedCount(2)
        await gate.finishNext(with: .success(()))

        #expect(await t1.value == .superseded)
        #expect(await barrier.value == .superseded)
        #expect(await t2.value == .reloadRequired(
            state: offState,
            snapshot: LivePlaybackSnapshot(positionMs: 11_000, autoplay: true)
        ))
        #expect(await gate.received == [
            TrackStreamSelection(subtitleStreamID: 10),
            TrackStreamSelection(subtitleStreamID: 0),
        ])
        #expect(await gate.maxConcurrent == 1)
    }

    @Test func rapidQualityBarriersWhilePutInFlightExecuteOnlyLatestBarrier() async {
        let movText = MediaStream(id: 20, streamType: 3, codec: "mov_text", language: "English")
        let initial = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: movText.id)
        let coordinator = TrackSwitchCoordinator(initialState: initial)
        let gate = PersistGate()

        let t1 = coordinator.submit(
            selection: TrackStreamSelection(audioStreamID: 2),
            proposedState: TrackSwitchState(selectedAudioID: 2, selectedSubtitleID: movText.id, forceHLSAudioRemux: true),
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 2_000, autoplay: true) }
        )
        await gate.waitForReceivedCount(1)

        let b720 = coordinator.enqueueBarrier(
            transformState: { state in
                var updated = state
                updated.subtitleDeliveryMode = PlaybackPlanner.effectiveSubtitleMode(for: movText, quality: .p720)
                updated.isBurningSubtitles = updated.subtitleDeliveryMode == .burn
                return updated
            },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 2_500, autoplay: true) }
        )
        let bOriginal = coordinator.enqueueBarrier(
            transformState: { state in
                var updated = state
                updated.subtitleDeliveryMode = PlaybackPlanner.effectiveSubtitleMode(for: movText, quality: .original)
                updated.isBurningSubtitles = updated.subtitleDeliveryMode == .burn
                return updated
            },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 3_000, autoplay: true) }
        )

        await gate.finishNext(with: .success(()))

        #expect(await t1.value == .superseded)
        #expect(await b720.value == .superseded)
        #expect(await bOriginal.value == .executed(
            state: initial,
            snapshot: LivePlaybackSnapshot(positionMs: 3_000, autoplay: true)
        ))
        #expect(await gate.maxConcurrent == 1)
    }

    @Test func effectiveSubtitleModeAndPlannerPreserveEmbeddedCaptionsAcrossQualityChanges() throws {
        func query(_ url: URL) -> [String: String] {
            let items = URLComponents(url: url, resolvingAgainstBaseURL: false)?.queryItems ?? []
            return Dictionary(items.map { ($0.name, $0.value ?? "") }, uniquingKeysWith: { _, last in last })
        }

        let embeddedMovText = MediaStream(id: 10, streamType: 3, codec: "mov_text", language: "English")
        let externalSRT = MediaStream(id: 20, streamType: 3, key: "/library/streams/20", codec: "srt", language: "English")
        let bitmapPGS = MediaStream(id: 30, streamType: 3, codec: "pgs", language: "English")

        // Pure helper matrix.
        #expect(PlaybackPlanner.effectiveSubtitleMode(for: nil, quality: .original) == nil)
        #expect(PlaybackPlanner.effectiveSubtitleMode(for: nil, quality: .p720) == nil)
        #expect(PlaybackPlanner.effectiveSubtitleMode(for: nil, quality: .original, forceHLSAudioRemux: true) == nil)

        #expect(PlaybackPlanner.effectiveSubtitleMode(for: externalSRT, quality: .original) == nil)
        #expect(PlaybackPlanner.effectiveSubtitleMode(for: externalSRT, quality: .p720) == nil)
        #expect(PlaybackPlanner.effectiveSubtitleMode(for: externalSRT, quality: .original, forceHLSAudioRemux: true) == nil)

        #expect(PlaybackPlanner.effectiveSubtitleMode(for: embeddedMovText, quality: .original, nativeTrackMatched: true) == nil)
        #expect(PlaybackPlanner.effectiveSubtitleMode(for: embeddedMovText, quality: .original, nativeTrackMatched: false) == .burn)
        #expect(PlaybackPlanner.effectiveSubtitleMode(for: embeddedMovText, quality: .p720, nativeTrackMatched: true) == .burn)
        #expect(PlaybackPlanner.effectiveSubtitleMode(for: embeddedMovText, quality: .p1080, nativeTrackMatched: true) == .burn)
        #expect(PlaybackPlanner.effectiveSubtitleMode(for: embeddedMovText, quality: .p480, nativeTrackMatched: true) == .burn)
        #expect(PlaybackPlanner.effectiveSubtitleMode(for: embeddedMovText, quality: .original, forceHLSAudioRemux: true, nativeTrackMatched: true) == .burn)

        #expect(PlaybackPlanner.effectiveSubtitleMode(for: bitmapPGS, quality: .original, nativeTrackMatched: true) == .burn)
        #expect(PlaybackPlanner.effectiveSubtitleMode(for: bitmapPGS, quality: .p720, nativeTrackMatched: true) == .burn)

        // End-to-end PlaybackPlanner.plan transitions on a direct-playable MP4.
        let mp4 = try Fixtures.item(type: "movie", container: "mp4", videoCodec: "h264", audioCodec: "aac", width: 1920)

        // 1. Original Direct Play with native embedded mov_text stays Direct Play.
        let originalMovText = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: mp4,
            decoder: .avFoundation,
            offsetSeconds: 45,
            viewport: (1920, 1080),
            quality: .original,
            selectedSubtitle: embeddedMovText
        )
        guard case .direct = originalMovText else {
            Issue.record("expected Direct Play for embedded mov_text on Original, got \(originalMovText)")
            return
        }

        // 2. Lowering quality to 720p while embedded mov_text is active emits subtitles=burn&subtitleSize=100.
        let p720MovText = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: mp4,
            decoder: .avFoundation,
            offsetSeconds: 45,
            viewport: (1920, 1080),
            quality: .p720,
            selectedSubtitle: embeddedMovText
        )
        guard case let .hls(p720URL, _, _, _) = p720MovText else {
            Issue.record("expected HLS transcode for 720p with embedded mov_text, got \(p720MovText)")
            return
        }
        let q720 = query(p720URL)
        #expect(q720["subtitles"] == "burn")
        #expect(q720["subtitleSize"] == "100")
        #expect(q720["directStream"] == "0")
        #expect(q720["maxVideoBitrate"] == "4000")
        #expect(q720["videoResolution"] == "1280x720")

        // 3. Audio remux while embedded mov_text is active also preserves captions via burn.
        let remuxMovText = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: mp4,
            decoder: .avFoundation,
            offsetSeconds: 45,
            viewport: (1920, 1080),
            quality: .original,
            selectedSubtitle: embeddedMovText,
            forceHLSAudioRemux: true
        )
        guard case let .hls(remuxURL, _, _, _) = remuxMovText else {
            Issue.record("expected HLS transcode for audio remux with embedded mov_text, got \(remuxMovText)")
            return
        }
        #expect(query(remuxURL)["subtitles"] == "burn")
        #expect(query(remuxURL)["subtitleSize"] == "100")
        #expect(query(remuxURL)["directStream"] == "0")

        // 4. Returning to Original (with no audio remux) restores Direct Play for mov_text.
        let restoredOriginal = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: mp4,
            decoder: .avFoundation,
            offsetSeconds: 50,
            viewport: (1920, 1080),
            quality: .original,
            subtitleMode: PlaybackPlanner.effectiveSubtitleMode(for: embeddedMovText, quality: .original),
            selectedSubtitle: embeddedMovText
        )
        guard case .direct = restoredOriginal else {
            Issue.record("expected Direct Play after returning to Original with mov_text, got \(restoredOriginal)")
            return
        }

        // 5. Returning to Original with PGS keeps subtitles=burn&subtitleSize=100.
        let originalPGS = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: mp4,
            decoder: .avFoundation,
            offsetSeconds: 50,
            viewport: (1920, 1080),
            quality: .original,
            subtitleMode: PlaybackPlanner.effectiveSubtitleMode(for: bitmapPGS, quality: .original),
            selectedSubtitle: bitmapPGS
        )
        guard case let .hls(pgsURL, _, _, _) = originalPGS else {
            Issue.record("expected HLS burn for PGS on Original, got \(originalPGS)")
            return
        }
        #expect(query(pgsURL)["subtitles"] == "burn")
        #expect(query(pgsURL)["subtitleSize"] == "100")

        // 6. External sidecar text subtitle and Off stay subtitles=none even on 720p transcode.
        let p720Sidecar = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: mp4,
            decoder: .avFoundation,
            offsetSeconds: 45,
            viewport: (1920, 1080),
            quality: .p720,
            selectedSubtitle: externalSRT
        )
        guard case let .hls(sidecarURL, _, _, _) = p720Sidecar else {
            Issue.record("expected HLS for 720p with external SRT, got \(p720Sidecar)")
            return
        }
        #expect(query(sidecarURL)["subtitles"] == "none")
        #expect(query(sidecarURL)["subtitleSize"] == nil)

        let p720Off = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: mp4,
            decoder: .avFoundation,
            offsetSeconds: 45,
            viewport: (1920, 1080),
            quality: .p720,
            selectedSubtitle: nil
        )
        guard case let .hls(offURL, _, _, _) = p720Off else {
            Issue.record("expected HLS for 720p with subtitles Off, got \(p720Off)")
            return
        }
        #expect(query(offURL)["subtitles"] == "none")
        #expect(query(offURL)["subtitleSize"] == nil)

        // 7. Incompatible container (MKV) on Original still burns embedded text subtitles instead of dropping them.
        let mkv = try Fixtures.item(type: "movie", container: "mkv", videoCodec: "hevc", audioCodec: "dca", width: 3840)
        let mkvMovText = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: mkv,
            decoder: .avFoundation,
            offsetSeconds: 45,
            viewport: (1920, 1080),
            quality: .original,
            selectedSubtitle: embeddedMovText
        )
        guard case let .hls(mkvURL, _, _, _) = mkvMovText else {
            Issue.record("expected HLS for MKV with embedded mov_text, got \(mkvMovText)")
            return
        }
        #expect(query(mkvURL)["subtitles"] == "burn")
        #expect(query(mkvURL)["subtitleSize"] == "100")
    }

    @Test func unmatchedEmbeddedSubtitlePreservesBurnAtOriginalQualityAndShortLabelIsOriginal() throws {
        func query(_ url: URL) -> [String: String] {
            let items = URLComponents(url: url, resolvingAgainstBaseURL: false)?.queryItems ?? []
            return Dictionary(items.map { ($0.name, $0.value ?? "") }, uniquingKeysWith: { _, last in last })
        }

        // Verify PlaybackQuality.original shortLabel matches cross-platform convention.
        #expect(PlaybackQuality.original.shortLabel == "Original")
        #expect(PlaybackQuality.p1080.shortLabel == "1080p")
        #expect(PlaybackQuality.p720.shortLabel == "720p")
        #expect(PlaybackQuality.p480.shortLabel == "480p")

        let undecodableEmbeddedASS = MediaStream(id: 42, streamType: 3, codec: "ass", language: "English")
        let nativeMovText = MediaStream(id: 43, streamType: 3, codec: "mov_text", language: "English")
        let mp4 = try Fixtures.item(type: "movie", container: "mp4", videoCodec: "h264", audioCodec: "aac", width: 1920)

        // Returning from 720p -> Original for an embedded subtitle previously found unmatched on Direct Play
        // (nativeTrackMatched: false) MUST preserve `.burn` so captions never disappear.
        let modeAt720 = PlaybackPlanner.effectiveSubtitleMode(
            for: undecodableEmbeddedASS,
            quality: .p720,
            nativeTrackMatched: false
        )
        let modeBackAtOriginal = PlaybackPlanner.effectiveSubtitleMode(
            for: undecodableEmbeddedASS,
            quality: .original,
            nativeTrackMatched: false
        )
        #expect(modeAt720 == .burn)
        #expect(modeBackAtOriginal == .burn)

        let plannedBurnAtOriginal = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: mp4,
            decoder: .avFoundation,
            offsetSeconds: 60,
            viewport: (1920, 1080),
            quality: .original,
            burnSubtitles: modeBackAtOriginal == .burn,
            subtitleMode: modeBackAtOriginal,
            selectedSubtitle: undecodableEmbeddedASS
        )
        guard case let .hls(burnURL, _, _, _) = plannedBurnAtOriginal else {
            Issue.record("expected HLS burn for unmatched embedded subtitle on Original, got \(plannedBurnAtOriginal)")
            return
        }
        #expect(query(burnURL)["subtitles"] == "burn")
        #expect(query(burnURL)["subtitleSize"] == "100")
        #expect(query(burnURL)["directStream"] == "0")

        // Meanwhile, natively matched embedded mov_text returning from 720p -> Original restores Direct Play.
        let nativeModeBackAtOriginal = PlaybackPlanner.effectiveSubtitleMode(
            for: nativeMovText,
            quality: .original,
            nativeTrackMatched: true
        )
        #expect(nativeModeBackAtOriginal == nil)
        let plannedDirectAtOriginal = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: mp4,
            decoder: .avFoundation,
            offsetSeconds: 60,
            viewport: (1920, 1080),
            quality: .original,
            burnSubtitles: false,
            subtitleMode: nativeModeBackAtOriginal,
            selectedSubtitle: nativeMovText
        )
        guard case .direct = plannedDirectAtOriginal else {
            Issue.record("expected Direct Play for matched mov_text returning to Original, got \(plannedDirectAtOriginal)")
            return
        }
    }

    @Test func barrierAbortsAndPreservesStateWhenReconcileFailsThenSucceedsOnRetry() async {
        @MainActor
        final class QualityBarrierProbe {
            var quality: PlaybackQuality = .original
            var transformCalls = 0
            var snapshotCalls = 0
            var reloadCalls = 0
            var failedErrors: [PlexError] = []
        }

        let movText = MediaStream(id: 20, streamType: 3, codec: "mov_text", language: "English")
        let initial = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: movText.id)
        let coordinator = TrackSwitchCoordinator(initialState: initial)
        let gate = PersistGate(initialServerSelection: initial.streamSelection)
        let probe = QualityBarrierProbe()
        let reconcileError = PlexError.httpStatus(
            operation: "Select media streams for part 88",
            url: "https://server.plex.direct/library/parts/88",
            status: 503
        )

        let inFlightProposal = TrackSwitchState(
            selectedAudioID: 1,
            selectedSubtitleID: 10,
            isBurningSubtitles: true,
            subtitleDeliveryMode: .burn
        )

        // 1. Start t1 (sub 10) and wait until its PUT is in flight on PMS.
        let t1 = coordinator.submit(
            selection: inFlightProposal.streamSelection,
            proposedState: inFlightProposal,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 10_000, autoplay: true) }
        )
        await gate.waitForReceivedCount(1)

        // 2. Enqueue quality change to 720p while t1 is in flight (quality is NOT mutated eagerly).
        let b1 = coordinator.enqueueBarrier(
            transformState: { committed in
                probe.transformCalls += 1
                var updated = committed
                let mode = PlaybackPlanner.effectiveSubtitleMode(for: movText, quality: .p720)
                updated.subtitleDeliveryMode = mode
                updated.isBurningSubtitles = (mode == .burn)
                return updated
            },
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: {
                probe.snapshotCalls += 1
                return LivePlaybackSnapshot(positionMs: 12_000, autoplay: true)
            },
            onComplete: { outcome in
                switch outcome {
                case .executed:
                    probe.quality = .p720
                    probe.reloadCalls += 1
                case let .reconciliationFailed(rolledBackTo, error):
                    #expect(rolledBackTo == initial)
                    probe.failedErrors.append(error)
                case .superseded:
                    break
                }
            }
        )

        // 3. t1 succeeds on PMS (drifting PMS to sub 10), then barrier's reconcile PUT fails with 503.
        await gate.finishNext(with: .success(()))
        await gate.waitForReceivedCount(2)
        await gate.finishNext(with: .failure(reconcileError))

        #expect(await t1.value == .superseded)
        #expect(await b1.value == .reconciliationFailed(rolledBackTo: initial, error: reconcileError))
        // Barrier aborted cleanly: transformState, readLiveSnapshot, reload, and quality mutation never ran.
        #expect(probe.transformCalls == 0)
        #expect(probe.snapshotCalls == 0)
        #expect(probe.reloadCalls == 0)
        #expect(probe.quality == .original)
        #expect(probe.failedErrors == [reconcileError])
        #expect(coordinator.committedState == initial)
        #expect(coordinator.activeState == initial)
        // Ambiguous reconciliation failure marks serverPersistence `.unknown` so retry reconciles PMS again.
        #expect(coordinator.serverPersistence == .unknown)
        #expect(coordinator.persistedSelection == nil)
        #expect(await gate.serverSelection == TrackStreamSelection(audioStreamID: 1, subtitleStreamID: 10))

        // 4. User retries 720p -> reconcile PUT runs again, succeeds, and barrier executes!
        let b2 = coordinator.enqueueBarrier(
            transformState: { committed in
                probe.transformCalls += 1
                var updated = committed
                let mode = PlaybackPlanner.effectiveSubtitleMode(for: movText, quality: .p720)
                updated.subtitleDeliveryMode = mode
                updated.isBurningSubtitles = (mode == .burn)
                return updated
            },
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: {
                probe.snapshotCalls += 1
                return LivePlaybackSnapshot(positionMs: 14_000, autoplay: true)
            },
            onComplete: { outcome in
                if case .executed = outcome {
                    probe.quality = .p720
                    probe.reloadCalls += 1
                }
            }
        )
        await gate.waitForReceivedCount(3)
        await gate.finishNext(with: .success(()))

        let expectedBurnState = TrackSwitchState(
            selectedAudioID: 1,
            selectedSubtitleID: movText.id,
            isBurningSubtitles: true,
            subtitleDeliveryMode: .burn
        )
        #expect(await b2.value == .executed(
            state: expectedBurnState,
            snapshot: LivePlaybackSnapshot(positionMs: 14_000, autoplay: true)
        ))
        #expect(probe.transformCalls == 1)
        #expect(probe.snapshotCalls == 1)
        #expect(probe.reloadCalls == 1)
        #expect(probe.quality == .p720)
        #expect(coordinator.committedState == expectedBurnState)
        #expect(coordinator.activeState == expectedBurnState)
        #expect(coordinator.persistedSelection == initial.streamSelection)
        #expect(await gate.serverSelection == initial.streamSelection)
        #expect(await gate.received == [
            TrackStreamSelection(audioStreamID: 1, subtitleStreamID: 10),
            TrackStreamSelection(audioStreamID: 1, subtitleStreamID: 20),
            TrackStreamSelection(audioStreamID: 1, subtitleStreamID: 20),
        ])
        #expect(await gate.maxConcurrent == 1)
    }

    @Test func syncCommittedPreservesPersistedSelectionDriftAcrossMetadataRefresh() async {
        let initial = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: 20)
        let coordinator = TrackSwitchCoordinator(initialState: initial)
        let gate = PersistGate(initialServerSelection: initial.streamSelection)
        let reconcileError = PlexError.httpStatus(
            operation: "Select media streams for part 99",
            url: "https://server.plex.direct/library/parts/99",
            status: 503
        )

        // 1. Drift PMS via superseded PUT followed by failed barrier reconciliation.
        let sub10 = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: 10, isBurningSubtitles: true, subtitleDeliveryMode: .burn)
        let t1 = coordinator.submit(
            selection: sub10.streamSelection,
            proposedState: sub10,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 1_000, autoplay: true) }
        )
        await gate.waitForReceivedCount(1)

        let failedBarrier = coordinator.enqueueBarrier(
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 1_500, autoplay: true) }
        )
        await gate.finishNext(with: .success(()))
        await gate.waitForReceivedCount(2)
        await gate.finishNext(with: .failure(reconcileError))
        #expect(await t1.value == .superseded)
        #expect(await failedBarrier.value == .reconciliationFailed(rolledBackTo: initial, error: reconcileError))
        #expect(coordinator.serverPersistence == .unknown)

        // 2. Metadata enrichment completes and calls syncCommitted -> must NOT clear `.unknown`!
        coordinator.syncCommitted(audioID: 1, subtitleID: 20)
        #expect(coordinator.serverPersistence == .unknown)
        #expect(coordinator.committedState.streamSelection == TrackStreamSelection(audioStreamID: 1, subtitleStreamID: 20))

        // 3. Subsequent barrier still sees `.unknown` and reconciles PMS back to (1, 20).
        let retryBarrier = coordinator.enqueueBarrier(
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 2_000, autoplay: true) }
        )
        await gate.waitForReceivedCount(3)
        await gate.finishNext(with: .success(()))
        #expect(await retryBarrier.value == .executed(
            state: initial,
            snapshot: LivePlaybackSnapshot(positionMs: 2_000, autoplay: true)
        ))
        #expect(coordinator.serverPersistence == .confirmed(initial.streamSelection))
        #expect(coordinator.persistedSelection == initial.streamSelection)
        #expect(await gate.serverSelection == initial.streamSelection)

        // 4. On a fresh item with confirmed baseline, syncCommitted advances the confirmed baseline (zero extra PUTs).
        let freshCoordinator = TrackSwitchCoordinator(initialState: TrackSwitchState())
        let freshGate = PersistGate()
        freshCoordinator.syncCommitted(audioID: 7, subtitleID: nil)
        #expect(freshCoordinator.serverPersistence == .confirmed(TrackStreamSelection(audioStreamID: 7, subtitleStreamID: 0)))
        let freshBarrier = freshCoordinator.enqueueBarrier(
            reconcilePersist: { selection throws(PlexError) in try await freshGate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 0, autoplay: true) }
        )
        #expect(await freshBarrier.value == .executed(
            state: TrackSwitchState(selectedAudioID: 7, selectedSubtitleID: nil),
            snapshot: LivePlaybackSnapshot(positionMs: 0, autoplay: true)
        ))
        #expect(await freshGate.received.isEmpty)
    }

    @Test func failedSaveAndFailedCompensatingRestoreReportsBothErrorsAndRetainsDrift() async {
        let initial = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: 20)
        let coordinator = TrackSwitchCoordinator(initialState: initial)
        let gate = PersistGate(initialServerSelection: initial.streamSelection)
        let persistError = PlexError.httpStatus(
            operation: "Select media streams for part 77",
            url: "https://server.plex.direct/library/parts/77",
            status: 503
        )
        let restoreError = PlexError.httpStatus(
            operation: "Select media streams for part 77",
            url: "https://server.plex.direct/library/parts/77",
            status: 502
        )

        let sub10 = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: 10, isBurningSubtitles: true, subtitleDeliveryMode: .burn)
        let sub11 = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: 11, isBurningSubtitles: true, subtitleDeliveryMode: .burn)

        let t1 = coordinator.submit(
            selection: sub10.streamSelection,
            proposedState: sub10,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 10_000, autoplay: true) }
        )
        await gate.waitForReceivedCount(1)

        let t2 = coordinator.submit(
            selection: sub11.streamSelection,
            proposedState: sub11,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 11_000, autoplay: true) }
        )

        // t1 lands on PMS (drifting PMS to sub 10), t2 fails with 503, compensating restore fails with 502.
        await gate.finishNext(with: .success(()))
        await gate.waitForReceivedCount(2)
        await gate.finishNext(with: .failure(persistError))
        await gate.waitForReceivedCount(3)
        await gate.finishNext(with: .failure(restoreError))

        #expect(await t1.value == .superseded)
        #expect(await t2.value == .failed(rolledBackTo: initial, error: persistError, restoreError: restoreError))
        #expect(coordinator.committedState == initial)
        #expect(coordinator.activeState == initial)
        // Failed compensating restore marks serverPersistence `.unknown` so the next barrier reconciles PMS back to (1, 20).
        #expect(coordinator.serverPersistence == .unknown)
        #expect(coordinator.persistedSelection == nil)
        #expect(await gate.serverSelection == TrackStreamSelection(audioStreamID: 1, subtitleStreamID: 10))

        // Next barrier detects drift and reconciles PMS cleanly.
        let barrier = coordinator.enqueueBarrier(
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 12_000, autoplay: true) }
        )
        await gate.waitForReceivedCount(4)
        await gate.finishNext(with: .success(()))
        #expect(await barrier.value == .executed(
            state: initial,
            snapshot: LivePlaybackSnapshot(positionMs: 12_000, autoplay: true)
        ))
        #expect(coordinator.persistedSelection == initial.streamSelection)
        #expect(await gate.serverSelection == initial.streamSelection)
        #expect(await gate.maxConcurrent == 1)
    }

    @Test func directPlayUnmatchedSubtitleFallbackFiresOncePersistsAcrossQualityReloadAndResetsOnNewItem() async throws {
        func query(_ url: URL) -> [String: String] {
            let items = URLComponents(url: url, resolvingAgainstBaseURL: false)?.queryItems ?? []
            return Dictionary(items.map { ($0.name, $0.value ?? "") }, uniquingKeysWith: { _, last in last })
        }

        // Direct-playable MP4 carrying an embedded ASS subtitle (id 42) that AVPlayer does not expose natively.
        let itemJSON: [String: Any] = [
            "ratingKey": "500",
            "key": "/library/metadata/500",
            "type": "movie",
            "title": "Direct Play Fallback Movie",
            "duration": 6_000_000,
            "Media": [[
                "videoCodec": "h264",
                "audioCodec": "aac",
                "width": 1920,
                "height": 1080,
                "Part": [[
                    "id": 5001,
                    "key": "/library/parts/5001/file",
                    "container": "mp4",
                    "Stream": [
                        ["id": 1, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng", "selected": true],
                        ["id": 42, "streamType": 3, "codec": "ass", "language": "English", "languageCode": "eng", "selected": true],
                    ],
                ]],
            ]],
        ]
        let item = try JSONDecoder().decode(MediaItem.self, from: JSONSerialization.data(withJSONObject: itemJSON))
        let assStream = try #require(item.subtitleStreams.first(where: { $0.id == 42 }))

        var fallback = DirectPlaySubtitleFallback()
        let coordinator = TrackSwitchCoordinator(initialState: TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: 42))

        // 1. Before native tracks finish loading, evaluateSubtitleTracks must NOT fire fallback or mark unmatched.
        fallback.beginLoad()
        let preLoadAction = fallback.evaluateSubtitleTracks(
            selectedSubtitleID: 42,
            plexSubtitleStreams: item.subtitleStreams,
            nativeSubtitleTracks: [],
            selectedNativeSubtitleIDs: [],
            isBurningSubtitles: false,
            subtitleDeliveryMode: nil,
            quality: .original,
            forceHLSAudioRemux: false,
            hasActiveTranscodeSession: false,
            canTriggerBurnFallback: true
        )
        #expect(preLoadAction == .none)
        #expect(fallback.unmatchedEmbeddedSubtitleIDs.isEmpty)
        #expect(fallback.attemptedBurnFallbackIDs.isEmpty)

        // 2. onTracksLoaded fires with zero matching AVPlayer subtitle tracks -> triggers one-shot burn fallback.
        fallback.markTracksLoaded()
        let firstAction = fallback.evaluateSubtitleTracks(
            selectedSubtitleID: 42,
            plexSubtitleStreams: item.subtitleStreams,
            nativeSubtitleTracks: [],
            selectedNativeSubtitleIDs: [],
            isBurningSubtitles: false,
            subtitleDeliveryMode: nil,
            quality: .original,
            forceHLSAudioRemux: false,
            hasActiveTranscodeSession: false,
            canTriggerBurnFallback: true
        )
        #expect(firstAction == .triggerBurnFallback(subtitleID: 42))
        #expect(fallback.unmatchedEmbeddedSubtitleIDs == [42])
        #expect(fallback.attemptedBurnFallbackIDs == [42])

        // 3. Repeated evaluation for the same unmatched subtitle ID must NOT re-trigger (guarded by attempted set).
        let secondAction = fallback.evaluateSubtitleTracks(
            selectedSubtitleID: 42,
            plexSubtitleStreams: item.subtitleStreams,
            nativeSubtitleTracks: [],
            selectedNativeSubtitleIDs: [],
            isBurningSubtitles: false,
            subtitleDeliveryMode: nil,
            quality: .original,
            forceHLSAudioRemux: false,
            hasActiveTranscodeSession: false,
            canTriggerBurnFallback: true
        )
        #expect(secondAction == .none)

        // 4. Execute the one-shot burn fallback barrier -> upgrades state to `.burn` and plans HLS burn-in.
        let burnBarrier = coordinator.enqueueBarrier(
            transformState: { committed in
                DirectPlaySubtitleFallback.applyBurnFallback(to: committed, subtitleID: 42)
            },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 15_000, autoplay: true) }
        )
        guard case let .executed(burnedState, _) = await burnBarrier.value else {
            Issue.record("expected one-shot burn fallback barrier to execute")
            return
        }
        #expect(burnedState.isBurningSubtitles)
        #expect(burnedState.subtitleDeliveryMode == .burn)
        fallback.beginLoad()

        // 5. Quality reload Original -> 720p -> Original preserves unmatched subtitle ID 42 and keeps burning!
        let p720State = fallback.reconciledTrackState(burnedState, for: item, quality: .p720)
        #expect(p720State.isBurningSubtitles)
        #expect(p720State.subtitleDeliveryMode == .burn)
        fallback.beginLoad()

        let backToOriginalState = fallback.reconciledTrackState(p720State, for: item, quality: .original)
        #expect(backToOriginalState.isBurningSubtitles)
        #expect(backToOriginalState.subtitleDeliveryMode == .burn)
        #expect(!fallback.isNativeTrackMatched(for: 42))

        let plannedOriginal = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: item,
            decoder: .avFoundation,
            offsetSeconds: 20,
            viewport: (1920, 1080),
            quality: .original,
            burnSubtitles: backToOriginalState.isBurningSubtitles,
            subtitleMode: backToOriginalState.subtitleDeliveryMode,
            selectedSubtitle: assStream
        )
        guard case let .hls(burnURL, _, _, _) = plannedOriginal else {
            Issue.record("expected HLS burn when returning 720p -> Original for unmatched subtitle 42, got \(plannedOriginal)")
            return
        }
        #expect(query(burnURL)["subtitles"] == "burn")
        #expect(query(burnURL)["subtitleSize"] == "100")
        #expect(query(burnURL)["directStream"] == "0")

        // 6. New item reset() clears unmatched & attempted sets and tracksLoaded flag cleanly.
        fallback.reset()
        #expect(fallback.unmatchedEmbeddedSubtitleIDs.isEmpty)
        #expect(fallback.attemptedBurnFallbackIDs.isEmpty)
        #expect(!fallback.tracksLoadedForCurrentLoad)
        #expect(fallback.isNativeTrackMatched(for: 42))

        // On the new item, an unmatched subtitle can trigger its one-shot fallback fresh.
        fallback.markTracksLoaded()
        let freshItemAction = fallback.evaluateSubtitleTracks(
            selectedSubtitleID: 42,
            plexSubtitleStreams: item.subtitleStreams,
            nativeSubtitleTracks: [],
            selectedNativeSubtitleIDs: [],
            isBurningSubtitles: false,
            subtitleDeliveryMode: nil,
            quality: .original,
            forceHLSAudioRemux: false,
            hasActiveTranscodeSession: false,
            canTriggerBurnFallback: true
        )
        #expect(freshItemAction == .triggerBurnFallback(subtitleID: 42))
    }

    @Test func directPlaySubtitleFallbackNeverFiresWhenNativeAVTrackMatchedAndRestoresDirectPlayOnOriginal() throws {
        let itemJSON: [String: Any] = [
            "ratingKey": "501",
            "key": "/library/metadata/501",
            "type": "movie",
            "title": "Native Matched Subtitle Movie",
            "duration": 6_000_000,
            "Media": [[
                "videoCodec": "h264",
                "audioCodec": "aac",
                "width": 1920,
                "height": 1080,
                "Part": [[
                    "id": 5002,
                    "key": "/library/parts/5002/file",
                    "container": "mp4",
                    "Stream": [
                        ["id": 1, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng", "selected": true],
                        ["id": 43, "streamType": 3, "codec": "mov_text", "language": "English", "languageCode": "eng", "selected": true],
                    ],
                ]],
            ]],
        ]
        let item = try JSONDecoder().decode(MediaItem.self, from: JSONSerialization.data(withJSONObject: itemJSON))
        let movTextStream = try #require(item.subtitleStreams.first(where: { $0.id == 43 }))
        let nativeTrack = MediaTrackDescriptor(id: "av-sub-0", index: 0, displayName: "English", languageCode: "en")

        var fallback = DirectPlaySubtitleFallback()
        fallback.beginLoad()
        fallback.markTracksLoaded()

        // 1. Native track matches -> selects AVPlayer track directly and NEVER triggers burn fallback.
        let action = fallback.evaluateSubtitleTracks(
            selectedSubtitleID: 43,
            plexSubtitleStreams: item.subtitleStreams,
            nativeSubtitleTracks: [nativeTrack],
            selectedNativeSubtitleIDs: [],
            isBurningSubtitles: false,
            subtitleDeliveryMode: nil,
            quality: .original,
            forceHLSAudioRemux: false,
            hasActiveTranscodeSession: false,
            canTriggerBurnFallback: true
        )
        #expect(action == .selectNativeSubtitle(trackID: "av-sub-0"))
        #expect(fallback.unmatchedEmbeddedSubtitleIDs.isEmpty)
        #expect(fallback.attemptedBurnFallbackIDs.isEmpty)

        // Already-selected native track is a no-op.
        let alreadySelected = fallback.evaluateSubtitleTracks(
            selectedSubtitleID: 43,
            plexSubtitleStreams: item.subtitleStreams,
            nativeSubtitleTracks: [nativeTrack],
            selectedNativeSubtitleIDs: ["av-sub-0"],
            isBurningSubtitles: false,
            subtitleDeliveryMode: nil,
            quality: .original,
            forceHLSAudioRemux: false,
            hasActiveTranscodeSession: false,
            canTriggerBurnFallback: true
        )
        #expect(alreadySelected == .none)

        // 2. Quality reload 720p -> Original restores Direct Play because track 43 matched natively.
        let initialState = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: 43)
        let p720State = fallback.reconciledTrackState(initialState, for: item, quality: .p720)
        #expect(p720State.isBurningSubtitles)
        #expect(p720State.subtitleDeliveryMode == .burn)

        let backToOriginalState = fallback.reconciledTrackState(p720State, for: item, quality: .original)
        #expect(!backToOriginalState.isBurningSubtitles)
        #expect(backToOriginalState.subtitleDeliveryMode == nil)

        let plannedOriginal = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: item,
            decoder: .avFoundation,
            offsetSeconds: 20,
            viewport: (1920, 1080),
            quality: .original,
            burnSubtitles: backToOriginalState.isBurningSubtitles,
            subtitleMode: backToOriginalState.subtitleDeliveryMode,
            selectedSubtitle: movTextStream
        )
        guard case .direct = plannedOriginal else {
            Issue.record("expected Direct Play when returning 720p -> Original for matched mov_text, got \(plannedOriginal)")
            return
        }

        // 3. Offline / Live TV (`canTriggerBurnFallback: false`) never fires burn fallback or populates attempted set.
        var offlineFallback = DirectPlaySubtitleFallback()
        offlineFallback.markTracksLoaded()
        let offlineAction = offlineFallback.evaluateSubtitleTracks(
            selectedSubtitleID: 43,
            plexSubtitleStreams: item.subtitleStreams,
            nativeSubtitleTracks: [],
            selectedNativeSubtitleIDs: [],
            isBurningSubtitles: false,
            subtitleDeliveryMode: nil,
            quality: .original,
            forceHLSAudioRemux: false,
            hasActiveTranscodeSession: false,
            canTriggerBurnFallback: false
        )
        #expect(offlineAction == .none)
        #expect(offlineFallback.attemptedBurnFallbackIDs.isEmpty)
    }

    @Test func visiblePickerRollsBackToCommittedSubtitleOnQualityReconciliationFailureThenSucceedsOnRetry() async throws {
        @MainActor
        final class VisiblePickerMirror {
            var selectedAudioID: Int?
            var selectedSubtitleID: Int?
            var isBurningSubtitles = false
            var subtitleDeliveryMode: SubtitleDeliveryMode?
            var forceHLSAudioRemux = false
            var quality: PlaybackQuality = .original
            var pendingQuality: PlaybackQuality?
            var notices: [PlayerTrackNotice] = []
            var reloads: [(TrackSwitchState, LivePlaybackSnapshot)] = []

            func apply(_ visible: PlayerVisibleTrackState) {
                selectedAudioID = visible.selectedAudioID
                selectedSubtitleID = visible.selectedSubtitleID
                isBurningSubtitles = visible.isBurningSubtitles
                subtitleDeliveryMode = visible.subtitleDeliveryMode
                forceHLSAudioRemux = visible.forceHLSAudioRemux
                quality = visible.quality
                pendingQuality = visible.pendingQuality
            }
        }

        let itemJSON: [String: Any] = [
            "ratingKey": "600",
            "key": "/library/metadata/600",
            "type": "movie",
            "title": "Visible Picker Rollback Movie",
            "duration": 6_000_000,
            "Media": [[
                "videoCodec": "h264",
                "audioCodec": "aac",
                "width": 1920,
                "height": 1080,
                "Part": [[
                    "id": 6001,
                    "key": "/library/parts/6001/file",
                    "container": "mp4",
                    "Stream": [
                        ["id": 1, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng", "selected": true],
                        ["id": 10, "streamType": 3, "codec": "pgs", "language": "English", "languageCode": "eng", "selected": false],
                        ["id": 20, "streamType": 3, "codec": "mov_text", "language": "English", "languageCode": "eng", "selected": true],
                    ],
                ]],
            ]],
        ]
        let item = try JSONDecoder().decode(MediaItem.self, from: JSONSerialization.data(withJSONObject: itemJSON))
        let initial = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: 20)
        let session = PlayerTrackSession(initialState: initial, quality: .original)
        let picker = VisiblePickerMirror()
        picker.apply(session.visibleState)
        session.onVisibleStateChanged = { visible in
            picker.apply(visible)
        }
        session.onNotice = { notice in
            picker.notices.append(notice)
        }

        let gate = PersistGate(initialServerSelection: initial.streamSelection)
        let reconcileError = PlexError.httpStatus(
            operation: "Select media streams for part 6001",
            url: "https://server.plex.direct/library/parts/6001",
            status: 503
        )

        // 1. Playing subtitle 20 -> user selects subtitle 10; visible picker optimistically shows 10 while PUT is in flight.
        let maybeSubTask = session.selectSubtitleStream(
            10,
            in: item,
            nativeSubtitleTracks: [],
            serverName: "Home PMS",
            partID: 6001,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 10_000, autoplay: true) },
            onReload: { state, snapshot in picker.reloads.append((state, snapshot)) }
        )
        let subTask = try #require(maybeSubTask)
        await gate.waitForReceivedCount(1)
        #expect(picker.selectedSubtitleID == 10)
        #expect(picker.isBurningSubtitles == true)
        #expect(picker.subtitleDeliveryMode == .burn)
        #expect(session.visibleState.selectedSubtitleID == 10)
        #expect(session.committedState == initial)

        // 2. User selects 720p while subtitle 10 PUT is still in flight.
        let maybeBarrier1 = session.setQuality(
            .p720,
            for: item,
            isVideoPresentation: true,
            serverName: "Home PMS",
            activeItem: { item },
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 12_000, autoplay: true) },
            onReload: { state, snapshot in picker.reloads.append((state, snapshot)) }
        )
        let barrier1 = try #require(maybeBarrier1)
        #expect(picker.pendingQuality == .p720)
        #expect(picker.quality == .original)
        #expect(picker.selectedSubtitleID == 20)

        // 3. Subtitle 10 PUT succeeds (superseded), barrier reconciliation PUT for (1, 20) fails with 503.
        await gate.finishNext(with: .success(()))
        await gate.waitForReceivedCount(2)
        await gate.finishNext(with: .failure(reconcileError))

        #expect(await subTask.value == .superseded)
        #expect(await barrier1.value == .reconciliationFailed(rolledBackTo: initial, error: reconcileError))

        // 4. Visible picker rolled back cleanly to subtitle 20, quality remains .original, pendingQuality cleared, notice set, zero reload.
        #expect(picker.selectedAudioID == 1)
        #expect(picker.selectedSubtitleID == 20)
        #expect(picker.isBurningSubtitles == false)
        #expect(picker.subtitleDeliveryMode == nil)
        #expect(picker.quality == .original)
        #expect(picker.pendingQuality == nil)
        #expect(session.visibleState == PlayerVisibleTrackState(trackState: initial, quality: .original, pendingQuality: nil))
        #expect(picker.reloads.isEmpty)
        #expect(picker.notices.count == 1)
        #expect(session.lastNotice == picker.notices.first)
        #expect(session.lastNotice?.userMessage.contains("Quality stayed at Original") == true)
        #expect(session.serverPersistence == .unknown)
        #expect(session.persistedSelection == nil)

        // 5. Retrying 720p reconciles subtitle 20 on PMS, succeeds, and updates visible quality to .p720 with visible subtitle 20.
        let maybeBarrier2 = session.setQuality(
            .p720,
            for: item,
            isVideoPresentation: true,
            serverName: "Home PMS",
            activeItem: { item },
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 14_000, autoplay: true) },
            onReload: { state, snapshot in picker.reloads.append((state, snapshot)) }
        )
        let barrier2 = try #require(maybeBarrier2)
        await gate.waitForReceivedCount(3)
        await gate.finishNext(with: .success(()))

        let expectedBurnState = TrackSwitchState(
            selectedAudioID: 1,
            selectedSubtitleID: 20,
            isBurningSubtitles: true,
            subtitleDeliveryMode: .burn
        )
        #expect(await barrier2.value == .executed(
            state: expectedBurnState,
            snapshot: LivePlaybackSnapshot(positionMs: 14_000, autoplay: true)
        ))
        #expect(picker.selectedAudioID == 1)
        #expect(picker.selectedSubtitleID == 20)
        #expect(picker.isBurningSubtitles == true)
        #expect(picker.subtitleDeliveryMode == .burn)
        #expect(picker.quality == .p720)
        #expect(picker.pendingQuality == nil)
        #expect(session.visibleState == PlayerVisibleTrackState(trackState: expectedBurnState, quality: .p720, pendingQuality: nil))
        #expect(picker.reloads.count == 1)
        #expect(picker.reloads.first?.0 == expectedBurnState)
        #expect(await gate.serverSelection == TrackStreamSelection(audioStreamID: 1, subtitleStreamID: 20))
        #expect(await gate.received == [
            TrackStreamSelection(audioStreamID: 1, subtitleStreamID: 10),
            TrackStreamSelection(audioStreamID: 1, subtitleStreamID: 20),
            TrackStreamSelection(audioStreamID: 1, subtitleStreamID: 20),
        ])
    }

    @Test func visiblePickerRollsBackFromOptimisticSubtitleWhenQualityBarrierReconciliationSucceeds() async throws {
        let itemJSON: [String: Any] = [
            "ratingKey": "601",
            "key": "/library/metadata/601",
            "type": "movie",
            "title": "Reconcile Success Picker Sync Movie",
            "duration": 6_000_000,
            "Media": [[
                "videoCodec": "h264",
                "audioCodec": "aac",
                "width": 1920,
                "height": 1080,
                "Part": [[
                    "id": 6002,
                    "key": "/library/parts/6002/file",
                    "container": "mp4",
                    "Stream": [
                        ["id": 1, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng", "selected": true],
                        ["id": 10, "streamType": 3, "codec": "pgs", "language": "English", "languageCode": "eng", "selected": false],
                        ["id": 20, "streamType": 3, "codec": "mov_text", "language": "English", "languageCode": "eng", "selected": true],
                    ],
                ]],
            ]],
        ]
        let item = try JSONDecoder().decode(MediaItem.self, from: JSONSerialization.data(withJSONObject: itemJSON))
        let initial = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: 20)
        let session = PlayerTrackSession(initialState: initial, quality: .original)
        var latestVisible = session.visibleState
        var reloadCount = 0
        session.onVisibleStateChanged = { latestVisible = $0 }

        let gate = PersistGate(initialServerSelection: initial.streamSelection)

        // 1. Optimistically select subtitle 10 while PUT is in flight.
        let maybeSubTask = session.selectSubtitleStream(
            10,
            in: item,
            nativeSubtitleTracks: [],
            serverName: "Home PMS",
            partID: 6002,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 8_000, autoplay: true) }
        )
        let subTask = try #require(maybeSubTask)
        await gate.waitForReceivedCount(1)
        #expect(latestVisible.selectedSubtitleID == 10)

        // 2. Request 720p barrier while subtitle 10 PUT is in flight.
        let maybeBarrier = session.setQuality(
            .p720,
            for: item,
            isVideoPresentation: true,
            serverName: "Home PMS",
            activeItem: { item },
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 9_000, autoplay: true) },
            onReload: { _, _ in reloadCount += 1 }
        )
        let barrier = try #require(maybeBarrier)

        // 3. Subtitle 10 PUT succeeds (superseded), reconciliation PUT for (1, 20) SUCCEEDS.
        await gate.finishNext(with: .success(()))
        await gate.waitForReceivedCount(2)
        await gate.finishNext(with: .success(()))

        let expectedBurnState = TrackSwitchState(
            selectedAudioID: 1,
            selectedSubtitleID: 20,
            isBurningSubtitles: true,
            subtitleDeliveryMode: .burn
        )
        #expect(await subTask.value == .superseded)
        #expect(await barrier.value == .executed(
            state: expectedBurnState,
            snapshot: LivePlaybackSnapshot(positionMs: 9_000, autoplay: true)
        ))
        #expect(latestVisible == PlayerVisibleTrackState(trackState: expectedBurnState, quality: .p720, pendingQuality: nil))
        #expect(session.lastNotice == nil)
        #expect(reloadCount == 1)
        #expect(await gate.serverSelection == TrackStreamSelection(audioStreamID: 1, subtitleStreamID: 20))
    }

    @Test func retryAndBurnFallbackBarriersRollBackVisiblePickerOnReconciliationFailure() async throws {
        let itemJSON: [String: Any] = [
            "ratingKey": "602",
            "key": "/library/metadata/602",
            "type": "movie",
            "title": "Retry and Burn Rollback Movie",
            "duration": 6_000_000,
            "Media": [[
                "videoCodec": "h264",
                "audioCodec": "aac",
                "width": 1920,
                "height": 1080,
                "Part": [[
                    "id": 6003,
                    "key": "/library/parts/6003/file",
                    "container": "mp4",
                    "Stream": [
                        ["id": 1, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng", "selected": true],
                        ["id": 10, "streamType": 3, "codec": "pgs", "language": "English", "languageCode": "eng", "selected": false],
                        ["id": 20, "streamType": 3, "codec": "ass", "language": "English", "languageCode": "eng", "selected": true],
                    ],
                ]],
            ]],
        ]
        let item = try JSONDecoder().decode(MediaItem.self, from: JSONSerialization.data(withJSONObject: itemJSON))
        let initial = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: 20)
        let session = PlayerTrackSession(initialState: initial, quality: .original)
        var latestVisible = session.visibleState
        var reloadCount = 0
        session.onVisibleStateChanged = { latestVisible = $0 }

        let gate = PersistGate(initialServerSelection: initial.streamSelection)
        let reconcileError = PlexError.httpStatus(
            operation: "Select media streams for part 6003",
            url: "https://server.plex.direct/library/parts/6003",
            status: 503
        )

        // 1. retryCurrent supersedes optimistic subtitle 10 and fails reconciliation -> rolls visible picker back to 20.
        let maybeSubTask1 = session.selectSubtitleStream(
            10,
            in: item,
            nativeSubtitleTracks: [],
            serverName: "Home PMS",
            partID: 6003,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 5_000, autoplay: true) }
        )
        let subTask1 = try #require(maybeSubTask1)
        await gate.waitForReceivedCount(1)
        #expect(latestVisible.selectedSubtitleID == 10)

        let retryBarrier = session.retryCurrent(
            for: item,
            serverName: "Home PMS",
            activeItem: { item },
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 6_000, autoplay: true) },
            onReload: { _, _ in reloadCount += 1 }
        )
        await gate.finishNext(with: .success(()))
        await gate.waitForReceivedCount(2)
        await gate.finishNext(with: .failure(reconcileError))

        #expect(await subTask1.value == .superseded)
        #expect(await retryBarrier.value == .reconciliationFailed(rolledBackTo: initial, error: reconcileError))
        #expect(latestVisible == PlayerVisibleTrackState(trackState: initial, quality: .original, pendingQuality: nil))
        #expect(session.lastNotice?.userMessage.contains("Existing playback was kept") == true)
        #expect(reloadCount == 0)

        // 2. triggerOneShotBurnFallback supersedes optimistic subtitle 10 and fails reconciliation -> rolls visible picker back to 20.
        let maybeSubTask2 = session.selectSubtitleStream(
            10,
            in: item,
            nativeSubtitleTracks: [],
            serverName: "Home PMS",
            partID: 6003,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 7_000, autoplay: true) }
        )
        let subTask2 = try #require(maybeSubTask2)
        await gate.waitForReceivedCount(3)
        #expect(latestVisible.selectedSubtitleID == 10)

        let burnBarrierFailed = session.triggerOneShotBurnFallback(
            for: item,
            subtitleID: 20,
            serverName: "Home PMS",
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 8_000, autoplay: true) },
            onReload: { _, _ in reloadCount += 1 }
        )
        await gate.finishNext(with: .success(()))
        await gate.waitForReceivedCount(4)
        await gate.finishNext(with: .failure(reconcileError))

        #expect(await subTask2.value == .superseded)
        #expect(await burnBarrierFailed.value == .reconciliationFailed(rolledBackTo: initial, error: reconcileError))
        #expect(latestVisible == PlayerVisibleTrackState(trackState: initial, quality: .original, pendingQuality: nil))
        #expect(session.lastNotice?.userMessage.contains("before enabling burned subtitles") == true)
        #expect(reloadCount == 0)

        // 3. Re-running burn fallback reconciles (1, 20) and succeeds with burned subtitle 20 visible.
        let burnBarrierRetry = session.triggerOneShotBurnFallback(
            for: item,
            subtitleID: 20,
            serverName: "Home PMS",
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 9_000, autoplay: true) },
            onReload: { _, _ in reloadCount += 1 }
        )
        await gate.waitForReceivedCount(5)
        await gate.finishNext(with: .success(()))

        let expectedBurnState = TrackSwitchState(
            selectedAudioID: 1,
            selectedSubtitleID: 20,
            isBurningSubtitles: true,
            subtitleDeliveryMode: .burn
        )
        #expect(await burnBarrierRetry.value == .executed(
            state: expectedBurnState,
            snapshot: LivePlaybackSnapshot(positionMs: 9_000, autoplay: true)
        ))
        #expect(latestVisible == PlayerVisibleTrackState(trackState: expectedBurnState, quality: .original, pendingQuality: nil))
        #expect(reloadCount == 1)
        #expect(await gate.serverSelection == TrackStreamSelection(audioStreamID: 1, subtitleStreamID: 20))
    }

    @Test func ambiguousPutFailureReassertsCommittedStreamOnQualityBarrierThenSendsZeroExtraPuts() async throws {
        let itemJSON: [String: Any] = [
            "ratingKey": "700",
            "key": "/library/metadata/700",
            "type": "movie",
            "title": "Ambiguous PUT Failure Reproducer",
            "duration": 6_000_000,
            "Media": [[
                "videoCodec": "h264",
                "audioCodec": "aac",
                "width": 1920,
                "height": 1080,
                "Part": [[
                    "id": 7001,
                    "key": "/library/parts/7001/file",
                    "container": "mp4",
                    "Stream": [
                        ["id": 11, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng", "selected": true],
                        ["id": 12, "streamType": 2, "codec": "aac", "language": "Japanese", "languageCode": "jpn", "selected": false],
                    ],
                ]],
            ]],
        ]
        let item = try JSONDecoder().decode(MediaItem.self, from: JSONSerialization.data(withJSONObject: itemJSON))
        let nativeAudio = [
            MediaTrackDescriptor(id: "av-aud-0", index: 0, displayName: "English", languageCode: "en"),
            MediaTrackDescriptor(id: "av-aud-1", index: 1, displayName: "Japanese", languageCode: "ja"),
        ]
        let initial = TrackSwitchState(selectedAudioID: 11, selectedSubtitleID: nil)
        let session = PlayerTrackSession(initialState: initial, quality: .original)
        var latestVisible = session.visibleState
        var reloads: [(PlaybackQuality, TrackSwitchState, TrackStreamSelection?)] = []
        session.onVisibleStateChanged = { latestVisible = $0 }

        let gate = PersistGate(initialServerSelection: TrackStreamSelection(audioStreamID: 11, subtitleStreamID: 0))
        let networkDropError = PlexError.transport(
            operation: "Select media streams for part 7001",
            url: "https://server.plex.direct/library/parts/7001",
            reason: "The network connection was lost."
        )

        #expect(session.serverPersistence == .confirmed(TrackStreamSelection(audioStreamID: 11, subtitleStreamID: 0)))

        // 1. Playing (11, 0) -> select audio 12. PMS applies 12, then connection closes before response arrives.
        let maybeSwitch = session.selectAudioStream(
            12,
            in: item,
            nativeAudioTracks: nativeAudio,
            nativeSubtitleTracks: [],
            serverName: "Home PMS",
            partID: 7001,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 10_000, autoplay: true) }
        )
        let switchTask = try #require(maybeSwitch)
        await gate.waitForReceivedCount(1)
        await gate.finishNext(with: .failure(networkDropError), appliedOnServer: true)

        // 2. Switch fails, visible/committed audio stays 11, serverPersistence is .unknown, and only 1 PUT occurred.
        #expect(await switchTask.value == .failed(rolledBackTo: initial, error: networkDropError, restoreError: nil))
        #expect(session.committedState == initial)
        #expect(session.activeState == initial)
        #expect(latestVisible.selectedAudioID == 11)
        #expect(session.serverPersistence == .unknown)
        #expect(await gate.received == [TrackStreamSelection(audioStreamID: 12, subtitleStreamID: 0)])
        #expect(await gate.serverSelection == TrackStreamSelection(audioStreamID: 12, subtitleStreamID: 0))

        // 3. Reconnect and request 720p quality barrier -> PMS receives reassert PUT (11, 0) BEFORE reload!
        let maybeBarrier720 = session.setQuality(
            .p720,
            for: item,
            isVideoPresentation: true,
            serverName: "Home PMS",
            activeItem: { item },
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 12_000, autoplay: true) },
            onReload: { state, _ in
                reloads.append((session.quality, state, session.persistedSelection))
            }
        )
        let barrier720 = try #require(maybeBarrier720)
        await gate.waitForReceivedCount(2)
        // Reload has NOT happened yet while reassert PUT is still in flight.
        #expect(reloads.isEmpty)
        await gate.finishNext(with: .success(()))

        #expect(await barrier720.value == .executed(
            state: initial,
            snapshot: LivePlaybackSnapshot(positionMs: 12_000, autoplay: true)
        ))
        #expect(await gate.serverSelection == TrackStreamSelection(audioStreamID: 11, subtitleStreamID: 0))
        #expect(session.serverPersistence == .confirmed(TrackStreamSelection(audioStreamID: 11, subtitleStreamID: 0)))
        #expect(await gate.received == [
            TrackStreamSelection(audioStreamID: 12, subtitleStreamID: 0),
            TrackStreamSelection(audioStreamID: 11, subtitleStreamID: 0),
        ])
        #expect(reloads.count == 1)
        #expect(reloads.first?.0 == .p720)
        #expect(reloads.first?.1 == initial)
        #expect(reloads.first?.2 == TrackStreamSelection(audioStreamID: 11, subtitleStreamID: 0))
        #expect(latestVisible.quality == .p720)
        #expect(latestVisible.pendingQuality == nil)

        // 4. Subsequent 480p quality change sends ZERO extra PUTs.
        let maybeBarrier480 = session.setQuality(
            .p480,
            for: item,
            isVideoPresentation: true,
            serverName: "Home PMS",
            activeItem: { item },
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 14_000, autoplay: true) },
            onReload: { state, _ in
                reloads.append((session.quality, state, session.persistedSelection))
            }
        )
        let barrier480 = try #require(maybeBarrier480)
        #expect(await barrier480.value == .executed(
            state: initial,
            snapshot: LivePlaybackSnapshot(positionMs: 14_000, autoplay: true)
        ))
        #expect(await gate.received.count == 2)
        #expect(reloads.count == 2)
        #expect(latestVisible.quality == .p480)
    }

    @Test func ambiguousPutFailureAbortsBarrierWhenStillOfflineThenSucceedsOnRetry() async throws {
        let itemJSON: [String: Any] = [
            "ratingKey": "701",
            "key": "/library/metadata/701",
            "type": "movie",
            "title": "Ambiguous PUT Offline Retry Movie",
            "duration": 6_000_000,
            "Media": [[
                "videoCodec": "h264",
                "audioCodec": "aac",
                "width": 1920,
                "height": 1080,
                "Part": [[
                    "id": 7002,
                    "key": "/library/parts/7002/file",
                    "container": "mp4",
                    "Stream": [
                        ["id": 11, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng", "selected": true],
                        ["id": 12, "streamType": 2, "codec": "aac", "language": "Japanese", "languageCode": "jpn", "selected": false],
                    ],
                ]],
            ]],
        ]
        let item = try JSONDecoder().decode(MediaItem.self, from: JSONSerialization.data(withJSONObject: itemJSON))
        let nativeAudio = [
            MediaTrackDescriptor(id: "av-aud-0", index: 0, displayName: "English", languageCode: "en"),
            MediaTrackDescriptor(id: "av-aud-1", index: 1, displayName: "Japanese", languageCode: "ja"),
        ]
        let initial = TrackSwitchState(selectedAudioID: 11, selectedSubtitleID: nil)
        let session = PlayerTrackSession(initialState: initial, quality: .original)
        var latestVisible = session.visibleState
        var reloadCount = 0
        session.onVisibleStateChanged = { latestVisible = $0 }

        let gate = PersistGate(initialServerSelection: TrackStreamSelection(audioStreamID: 11, subtitleStreamID: 0))
        let dropError = PlexError.transport(
            operation: "Select media streams for part 7002",
            url: "https://server.plex.direct/library/parts/7002",
            reason: "The network connection was lost."
        )
        let offlineError = PlexError.transport(
            operation: "Select media streams for part 7002",
            url: "https://server.plex.direct/library/parts/7002",
            reason: "The Internet connection appears to be offline."
        )

        // 1. Ambiguous PUT failure leaves PMS on (12, 0) and client on (11, 0) with .unknown persistence.
        let maybeSwitch = session.selectAudioStream(
            12,
            in: item,
            nativeAudioTracks: nativeAudio,
            nativeSubtitleTracks: [],
            serverName: "Home PMS",
            partID: 7002,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 10_000, autoplay: true) }
        )
        let switchTask = try #require(maybeSwitch)
        await gate.waitForReceivedCount(1)
        await gate.finishNext(with: .failure(dropError), appliedOnServer: true)
        #expect(await switchTask.value == .failed(rolledBackTo: initial, error: dropError, restoreError: nil))
        #expect(session.serverPersistence == .unknown)

        // 2. User requests 720p while still offline -> reassert PUT fails -> barrier aborts with zero reload and keeps .original.
        let maybeBarrierFail = session.setQuality(
            .p720,
            for: item,
            isVideoPresentation: true,
            serverName: "Home PMS",
            activeItem: { item },
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 11_000, autoplay: true) },
            onReload: { _, _ in reloadCount += 1 }
        )
        let barrierFail = try #require(maybeBarrierFail)
        await gate.waitForReceivedCount(2)
        await gate.finishNext(with: .failure(offlineError))

        #expect(await barrierFail.value == .reconciliationFailed(rolledBackTo: initial, error: offlineError))
        #expect(reloadCount == 0)
        #expect(session.quality == .original)
        #expect(session.pendingQuality == nil)
        #expect(latestVisible == PlayerVisibleTrackState(trackState: initial, quality: .original, pendingQuality: nil))
        #expect(session.serverPersistence == .unknown)

        // 3. Network recovers -> retrying 720p reasserts (11, 0), reloads once, and confirms PMS state.
        let maybeBarrierRetry = session.setQuality(
            .p720,
            for: item,
            isVideoPresentation: true,
            serverName: "Home PMS",
            activeItem: { item },
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 12_000, autoplay: true) },
            onReload: { _, _ in reloadCount += 1 }
        )
        let barrierRetry = try #require(maybeBarrierRetry)
        await gate.waitForReceivedCount(3)
        await gate.finishNext(with: .success(()))

        #expect(await barrierRetry.value == .executed(
            state: initial,
            snapshot: LivePlaybackSnapshot(positionMs: 12_000, autoplay: true)
        ))
        #expect(reloadCount == 1)
        #expect(session.quality == .p720)
        #expect(session.serverPersistence == .confirmed(TrackStreamSelection(audioStreamID: 11, subtitleStreamID: 0)))
        #expect(await gate.serverSelection == TrackStreamSelection(audioStreamID: 11, subtitleStreamID: 0))
    }

    @Test func offlineCommitLocalPreservesServerPersistenceAndReconcilesOnReconnectQualityBarrier() async throws {
        let itemJSON: [String: Any] = [
            "ratingKey": "702",
            "key": "/library/metadata/702",
            "type": "movie",
            "title": "Offline CommitLocal Reconcile Movie",
            "duration": 6_000_000,
            "Media": [[
                "videoCodec": "h264",
                "audioCodec": "aac",
                "width": 1920,
                "height": 1080,
                "Part": [[
                    "id": 7003,
                    "key": "/library/parts/7003/file",
                    "container": "mp4",
                    "Stream": [
                        ["id": 11, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng", "selected": true],
                        ["id": 12, "streamType": 2, "codec": "aac", "language": "Japanese", "languageCode": "jpn", "selected": false],
                    ],
                ]],
            ]],
        ]
        let item = try JSONDecoder().decode(MediaItem.self, from: JSONSerialization.data(withJSONObject: itemJSON))
        let nativeAudio = [
            MediaTrackDescriptor(id: "av-aud-0", index: 0, displayName: "English", languageCode: "en"),
            MediaTrackDescriptor(id: "av-aud-1", index: 1, displayName: "Japanese", languageCode: "ja"),
        ]
        let initial = TrackSwitchState(selectedAudioID: 11, selectedSubtitleID: nil)
        let session = PlayerTrackSession(initialState: initial, quality: .original)
        let gate = PersistGate(initialServerSelection: TrackStreamSelection(audioStreamID: 11, subtitleStreamID: 0))
        var localSelectedTrackID: String?
        var reloadCount = 0

        // 1. Offline local audio change (serverName: nil, persist: nil) commits locally via commitLocal.
        let offlineTask = session.selectAudioStream(
            12,
            in: item,
            nativeAudioTracks: nativeAudio,
            nativeSubtitleTracks: [],
            serverName: nil,
            partID: 7003,
            persist: nil,
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 5_000, autoplay: true) },
            onLocalAudioSelect: { localSelectedTrackID = $0 }
        )
        #expect(offlineTask == nil)
        #expect(localSelectedTrackID == "av-aud-1")
        #expect(session.committedState.selectedAudioID == 12)
        #expect(session.activeState.selectedAudioID == 12)
        // Server persistence remains at the prior confirmed selection (11, 0), NOT wiped to (12, 0).
        #expect(session.serverPersistence == .confirmed(TrackStreamSelection(audioStreamID: 11, subtitleStreamID: 0)))

        // 2. User reconnects and selects 720p -> barrier detects (11, 0) != (12, 0) and reconciles PMS to (12, 0).
        let maybeBarrier720 = session.setQuality(
            .p720,
            for: item,
            isVideoPresentation: true,
            serverName: "Home PMS",
            activeItem: { item },
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 8_000, autoplay: true) },
            onReload: { _, _ in reloadCount += 1 }
        )
        let barrier720 = try #require(maybeBarrier720)
        await gate.waitForReceivedCount(1)
        #expect(reloadCount == 0)
        await gate.finishNext(with: .success(()))

        let expectedLocalState = TrackSwitchState(selectedAudioID: 12, selectedSubtitleID: nil)
        #expect(await barrier720.value == .executed(
            state: expectedLocalState,
            snapshot: LivePlaybackSnapshot(positionMs: 8_000, autoplay: true)
        ))
        #expect(reloadCount == 1)
        #expect(session.quality == .p720)
        #expect(session.serverPersistence == .confirmed(TrackStreamSelection(audioStreamID: 12, subtitleStreamID: 0)))
        #expect(await gate.serverSelection == TrackStreamSelection(audioStreamID: 12, subtitleStreamID: 0))
        #expect(await gate.received == [TrackStreamSelection(audioStreamID: 12, subtitleStreamID: 0)])

        // 3. Subsequent 480p barrier sends zero extra PUTs now that PMS matches (12, 0).
        let maybeBarrier480 = session.setQuality(
            .p480,
            for: item,
            isVideoPresentation: true,
            serverName: "Home PMS",
            activeItem: { item },
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 9_000, autoplay: true) },
            onReload: { _, _ in reloadCount += 1 }
        )
        let barrier480 = try #require(maybeBarrier480)
        #expect(await barrier480.value == .executed(
            state: expectedLocalState,
            snapshot: LivePlaybackSnapshot(positionMs: 9_000, autoplay: true)
        ))
        #expect(reloadCount == 2)
        #expect(await gate.received.count == 1)
    }

    @Test func rapidOriginalTo720pBackToOriginalCancelsPendingQualityWithZeroWastedReload() async throws {
        let itemJSON: [String: Any] = [
            "ratingKey": "703",
            "key": "/library/metadata/703",
            "type": "movie",
            "title": "Cancel Pending Quality Movie",
            "duration": 6_000_000,
            "Media": [[
                "videoCodec": "h264",
                "audioCodec": "aac",
                "width": 1920,
                "height": 1080,
                "Part": [[
                    "id": 7004,
                    "key": "/library/parts/7004/file",
                    "container": "mp4",
                    "Stream": [
                        ["id": 1, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng", "selected": true],
                        ["id": 10, "streamType": 3, "codec": "pgs", "language": "English", "languageCode": "eng", "selected": false],
                        ["id": 20, "streamType": 3, "codec": "mov_text", "language": "English", "languageCode": "eng", "selected": true],
                    ],
                ]],
            ]],
        ]
        let item = try JSONDecoder().decode(MediaItem.self, from: JSONSerialization.data(withJSONObject: itemJSON))
        let initial = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: 20)
        let session = PlayerTrackSession(initialState: initial, quality: .original)
        var visibleHistory: [PlayerVisibleTrackState] = []
        var reloadCount = 0
        session.onVisibleStateChanged = { visibleHistory.append($0) }

        let gate = PersistGate(initialServerSelection: initial.streamSelection)

        // 1. Start a track switch so the 720p barrier waits in flight behind it.
        let maybeSubTask = session.selectSubtitleStream(
            10,
            in: item,
            nativeSubtitleTracks: [],
            serverName: "Home PMS",
            partID: 7004,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 5_000, autoplay: true) },
            onReload: { _, _ in reloadCount += 1 }
        )
        let subTask = try #require(maybeSubTask)
        await gate.waitForReceivedCount(1)

        // 2. Tap 720p while the track switch PUT is in flight.
        let maybeBarrier720 = session.setQuality(
            .p720,
            for: item,
            isVideoPresentation: true,
            serverName: "Home PMS",
            activeItem: { item },
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 6_000, autoplay: true) },
            onReload: { _, _ in reloadCount += 1 }
        )
        let barrier720 = try #require(maybeBarrier720)
        #expect(session.quality == .original)
        #expect(session.pendingQuality == .p720)
        #expect(visibleHistory.last?.pendingQuality == .p720)

        // 3. Rapidly tap Original before 720p executes -> cancels pending 720p with ZERO wasted .original reload.
        let generationBeforeCancel = session.generation
        let cancelResult = session.setQuality(
            .original,
            for: item,
            isVideoPresentation: true,
            serverName: "Home PMS",
            activeItem: { item },
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 7_000, autoplay: true) },
            onReload: { _, _ in reloadCount += 1 }
        )
        #expect(cancelResult == nil)
        #expect(session.generation > generationBeforeCancel)
        #expect(session.quality == .original)
        #expect(session.pendingQuality == nil)
        #expect(visibleHistory.last == PlayerVisibleTrackState(trackState: initial, quality: .original, pendingQuality: nil))

        // 4. Release the in-flight subtitle PUT -> both subTask and barrier720 resolve .superseded, ZERO reloads!
        await gate.finishNext(with: .success(()))
        #expect(await subTask.value == .superseded)
        #expect(await barrier720.value == .superseded)
        #expect(reloadCount == 0)
        #expect(session.quality == .original)
        #expect(session.pendingQuality == nil)
        // Server drift from the superseded subtitle PUT is still tracked for any future barrier.
        #expect(session.serverPersistence == .confirmed(TrackStreamSelection(audioStreamID: 1, subtitleStreamID: 10)))

        // 5. Same cancellation also works when 720p has no prior PUT in flight (immediately queued).
        let maybeImmediate720 = session.setQuality(
            .p720,
            for: item,
            isVideoPresentation: true,
            serverName: "Home PMS",
            activeItem: { item },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 8_000, autoplay: true) },
            onReload: { _, _ in reloadCount += 1 }
        )
        let immediate720 = try #require(maybeImmediate720)
        #expect(session.pendingQuality == .p720)
        let immediateCancel = session.setQuality(
            .original,
            for: item,
            isVideoPresentation: true,
            serverName: "Home PMS",
            activeItem: { item },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 8_500, autoplay: true) },
            onReload: { _, _ in reloadCount += 1 }
        )
        #expect(immediateCancel == nil)
        #expect(await immediate720.value == .superseded)
        #expect(reloadCount == 0)
        #expect(session.quality == .original)
        #expect(session.pendingQuality == nil)
    }

    @Test func effectiveAudioExplicitSelectedBeatsDefaultAndFirstAcrossResetAndMetadataSync() throws {
        let item = try Fixtures.makeTestItem(
            ratingKey: "801",
            partID: 8001,
            title: "Effective Audio Selected Precedence",
            streams: [
                ["id": 1, "streamType": 1, "codec": "h264", "selected": true, "default": true],
                ["id": 5, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng"],
                ["id": 6, "streamType": 2, "codec": "aac", "language": "Japanese", "languageCode": "jpn", "default": true],
                ["id": 7, "streamType": 2, "codec": "aac", "language": "French", "languageCode": "fra", "selected": true],
                ["id": 20, "streamType": 3, "codec": "mov_text", "language": "English", "languageCode": "eng", "default": true],
            ]
        )
        let summaryItem = try Fixtures.makeTestItem(
            ratingKey: "801",
            partID: 8001,
            title: "Effective Audio Selected Precedence",
            streams: nil
        )

        // Shared helper ignores non-audio streams and applies selected > isDefault > first precedence.
        #expect(MediaStream.effectiveAudio(in: item.streams)?.id == 7)
        #expect(MediaStream.effectiveAudio(in: item.audioStreams)?.id == 7)
        #expect(MediaStream.effectiveAudio(in: []) == nil)
        #expect(MediaStream.effectiveAudio(in: item.subtitleStreams) == nil)

        // 1. resetForItem resolves audio 7 (explicit selected beats default 6 and first 5).
        let resetSession = PlayerTrackSession()
        var resetVisible = resetSession.visibleState
        resetSession.onVisibleStateChanged = { resetVisible = $0 }
        resetSession.resetForItem(item)

        #expect(resetSession.selectedAudioID == 7)
        #expect(resetSession.selectedSubtitleID == nil)
        #expect(resetVisible.selectedAudioID == 7)
        #expect(resetSession.committedState.selectedAudioID == 7)
        #expect(resetSession.serverPersistence == .confirmed(TrackStreamSelection(audioStreamID: 7, subtitleStreamID: 0)))

        // 2. syncMetadataStreamsIfUnchanged resolves audio 7 after initial summary load without streams.
        let syncSession = PlayerTrackSession()
        var syncVisible = syncSession.visibleState
        syncSession.onVisibleStateChanged = { syncVisible = $0 }
        syncSession.resetForItem(summaryItem)
        #expect(syncSession.selectedAudioID == nil)

        let synced = syncSession.syncMetadataStreamsIfUnchanged(from: item, expectedGeneration: syncSession.generation)
        #expect(synced)
        #expect(syncSession.selectedAudioID == 7)
        #expect(syncSession.selectedSubtitleID == nil)
        #expect(syncVisible.selectedAudioID == 7)
        #expect(syncSession.committedState.selectedAudioID == 7)
        #expect(syncSession.serverPersistence == .confirmed(TrackStreamSelection(audioStreamID: 7, subtitleStreamID: 0)))
    }

    @Test func effectiveAudioDefaultBeatsFirstAndBitmapSubtitlePersistsDefaultAudioAcrossResetAndMetadataSync() async throws {
        let bitmapSubtitleID = 30
        let item = try Fixtures.makeTestItem(
            ratingKey: "802",
            partID: 8002,
            title: "Default Audio Bitmap Subtitle Reproducer",
            streams: [
                ["id": 5, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng"],
                ["id": 6, "streamType": 2, "codec": "aac", "language": "Japanese", "languageCode": "jpn", "default": true],
                ["id": 7, "streamType": 2, "codec": "aac", "language": "French", "languageCode": "fra"],
                ["id": bitmapSubtitleID, "streamType": 3, "codec": "pgs", "language": "English", "languageCode": "eng"],
            ]
        )
        let summaryItem = try Fixtures.makeTestItem(
            ratingKey: "802",
            partID: 8002,
            title: "Default Audio Bitmap Subtitle Reproducer",
            streams: nil
        )
        let nativeAudioTracks = [
            MediaTrackDescriptor(id: "av-audio-0", index: 0, displayName: "English", languageCode: "en"),
            MediaTrackDescriptor(id: "av-audio-1", index: 1, displayName: "Japanese", languageCode: "ja"),
            MediaTrackDescriptor(id: "av-audio-2", index: 2, displayName: "French", languageCode: "fr"),
        ]

        #expect(MediaStream.effectiveAudio(in: item.audioStreams)?.id == 6)

        // 1. resetForItem picks default audio 6, matches native AV track for 6, and selecting bitmap subtitle persists (6, 30).
        let resetSession = PlayerTrackSession()
        var resetVisible = resetSession.visibleState
        var resetReloads: [TrackSwitchState] = []
        resetSession.onVisibleStateChanged = { resetVisible = $0 }
        resetSession.resetForItem(item)

        #expect(resetSession.selectedAudioID == 6)
        #expect(resetVisible.selectedAudioID == 6)
        #expect(resetSession.serverPersistence == .confirmed(TrackStreamSelection(audioStreamID: 6, subtitleStreamID: 0)))

        let resetSelectedStream = try #require(item.audioStreams.first(where: { $0.id == resetSession.selectedAudioID }))
        let resetMatchedAV = MediaStreamMatcher.match(
            stream: resetSelectedStream,
            in: nativeAudioTracks,
            plexStreams: item.audioStreams
        )
        #expect(resetMatchedAV?.id == "av-audio-1")

        let resetGate = PersistGate(initialServerSelection: TrackStreamSelection(audioStreamID: 6, subtitleStreamID: 0))
        let maybeResetSubTask = resetSession.selectSubtitleStream(
            bitmapSubtitleID,
            in: item,
            nativeSubtitleTracks: [],
            serverName: "Home PMS",
            partID: 8002,
            persist: { selection throws(PlexError) in try await resetGate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 15_000, autoplay: true) },
            onReload: { state, _ in resetReloads.append(state) }
        )
        let resetSubTask = try #require(maybeResetSubTask)
        await resetGate.waitForReceivedCount(1)
        await resetGate.finishNext(with: .success(()))

        let expectedBurnState = TrackSwitchState(
            selectedAudioID: 6,
            selectedSubtitleID: bitmapSubtitleID,
            isBurningSubtitles: true,
            subtitleDeliveryMode: .burn
        )
        #expect(await resetSubTask.value == .reloadRequired(
            state: expectedBurnState,
            snapshot: LivePlaybackSnapshot(positionMs: 15_000, autoplay: true)
        ))
        #expect(await resetGate.received == [TrackStreamSelection(audioStreamID: 6, subtitleStreamID: bitmapSubtitleID)])
        #expect(await resetGate.serverSelection == TrackStreamSelection(audioStreamID: 6, subtitleStreamID: bitmapSubtitleID))
        #expect(resetReloads == [expectedBurnState])
        #expect(resetVisible.selectedAudioID == 6)
        #expect(resetVisible.selectedSubtitleID == bitmapSubtitleID)
        #expect(resetVisible.isBurningSubtitles)

        // 2. syncMetadataStreamsIfUnchanged also picks default audio 6, matches native track av-audio-1, and persists (6, 30).
        let syncSession = PlayerTrackSession()
        var syncVisible = syncSession.visibleState
        var syncReloads: [TrackSwitchState] = []
        syncSession.onVisibleStateChanged = { syncVisible = $0 }
        syncSession.resetForItem(summaryItem)
        #expect(syncSession.selectedAudioID == nil)

        let synced = syncSession.syncMetadataStreamsIfUnchanged(from: item, expectedGeneration: syncSession.generation)
        #expect(synced)
        #expect(syncSession.selectedAudioID == 6)
        #expect(syncVisible.selectedAudioID == 6)
        #expect(syncSession.serverPersistence == .confirmed(TrackStreamSelection(audioStreamID: 6, subtitleStreamID: 0)))

        let syncSelectedStream = try #require(item.audioStreams.first(where: { $0.id == syncSession.selectedAudioID }))
        let syncMatchedAV = MediaStreamMatcher.match(
            stream: syncSelectedStream,
            in: nativeAudioTracks,
            plexStreams: item.audioStreams
        )
        #expect(syncMatchedAV?.id == "av-audio-1")

        let syncGate = PersistGate(initialServerSelection: TrackStreamSelection(audioStreamID: 6, subtitleStreamID: 0))
        let maybeSyncSubTask = syncSession.selectSubtitleStream(
            bitmapSubtitleID,
            in: item,
            nativeSubtitleTracks: [],
            serverName: "Home PMS",
            partID: 8002,
            persist: { selection throws(PlexError) in try await syncGate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 18_000, autoplay: true) },
            onReload: { state, _ in syncReloads.append(state) }
        )
        let syncSubTask = try #require(maybeSyncSubTask)
        await syncGate.waitForReceivedCount(1)
        await syncGate.finishNext(with: .success(()))

        #expect(await syncSubTask.value == .reloadRequired(
            state: expectedBurnState,
            snapshot: LivePlaybackSnapshot(positionMs: 18_000, autoplay: true)
        ))
        #expect(await syncGate.received == [TrackStreamSelection(audioStreamID: 6, subtitleStreamID: bitmapSubtitleID)])
        #expect(await syncGate.serverSelection == TrackStreamSelection(audioStreamID: 6, subtitleStreamID: bitmapSubtitleID))
        #expect(syncReloads == [expectedBurnState])
        #expect(syncVisible.selectedAudioID == 6)
        #expect(syncVisible.selectedSubtitleID == bitmapSubtitleID)
        #expect(syncVisible.isBurningSubtitles)
    }

    @Test func unflaggedAudioFallsBackToFirstAndReassertsFirstAfterDroppedPutAndQualityChange() async throws {
        let item = try Fixtures.makeTestItem(
            ratingKey: "803",
            partID: 8003,
            title: "Unflagged Audio Fallback Movie",
            streams: [
                ["id": 5, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng"],
                ["id": 7, "streamType": 2, "codec": "aac", "language": "French", "languageCode": "fra"],
            ]
        )
        let summaryItem = try Fixtures.makeTestItem(
            ratingKey: "803",
            partID: 8003,
            title: "Unflagged Audio Fallback Movie",
            streams: nil
        )
        let nativeAudioTracks = [
            MediaTrackDescriptor(id: "av-audio-0", index: 0, displayName: "English", languageCode: "en"),
            MediaTrackDescriptor(id: "av-audio-1", index: 1, displayName: "French", languageCode: "fr"),
        ]
        let dropError = PlexError.transport(
            operation: "Select media streams for part 8003",
            url: "https://server.plex.direct/library/parts/8003",
            reason: "The network connection was lost."
        )

        #expect(MediaStream.effectiveAudio(in: item.audioStreams)?.id == 5)

        func verifyFallbackAndReassert(viaMetadataSync: Bool) async throws {
            let session = PlayerTrackSession()
            var latestVisible = session.visibleState
            var reloads: [(PlaybackQuality, TrackSwitchState)] = []
            session.onVisibleStateChanged = { latestVisible = $0 }

            if viaMetadataSync {
                session.resetForItem(summaryItem)
                #expect(session.selectedAudioID == nil)
                let synced = session.syncMetadataStreamsIfUnchanged(from: item, expectedGeneration: session.generation)
                #expect(synced)
            } else {
                session.resetForItem(item)
            }

            let baseline = TrackSwitchState(selectedAudioID: 5, selectedSubtitleID: nil)
            #expect(session.selectedAudioID == 5)
            #expect(latestVisible.selectedAudioID == 5)
            #expect(session.committedState == baseline)
            #expect(session.serverPersistence == .confirmed(TrackStreamSelection(audioStreamID: 5, subtitleStreamID: 0)))

            // Select audio 7, server applies 7, then response drops before reaching the client.
            let gate = PersistGate(initialServerSelection: TrackStreamSelection(audioStreamID: 5, subtitleStreamID: 0))
            let maybeSwitch = session.selectAudioStream(
                7,
                in: item,
                nativeAudioTracks: nativeAudioTracks,
                nativeSubtitleTracks: [],
                serverName: "Home PMS",
                partID: 8003,
                persist: { selection throws(PlexError) in try await gate.call(selection) },
                readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 20_000, autoplay: true) }
            )
            let switchTask = try #require(maybeSwitch)
            await gate.waitForReceivedCount(1)
            await gate.finishNext(with: .failure(dropError), appliedOnServer: true)

            #expect(await switchTask.value == .failed(rolledBackTo: baseline, error: dropError, restoreError: nil))
            #expect(session.selectedAudioID == 5)
            #expect(latestVisible.selectedAudioID == 5)
            #expect(session.serverPersistence == .unknown)
            #expect(await gate.serverSelection == TrackStreamSelection(audioStreamID: 7, subtitleStreamID: 0))

            // Quality change barrier must reassert audio 5 on PMS before reloading.
            let maybeBarrier = session.setQuality(
                .p720,
                for: item,
                isVideoPresentation: true,
                serverName: "Home PMS",
                activeItem: { item },
                reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
                readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 22_000, autoplay: true) },
                onReload: { state, _ in reloads.append((session.quality, state)) }
            )
            let barrier = try #require(maybeBarrier)
            await gate.waitForReceivedCount(2)
            #expect(reloads.isEmpty)
            await gate.finishNext(with: .success(()))

            #expect(await barrier.value == .executed(
                state: baseline,
                snapshot: LivePlaybackSnapshot(positionMs: 22_000, autoplay: true)
            ))
            #expect(await gate.received == [
                TrackStreamSelection(audioStreamID: 7, subtitleStreamID: 0),
                TrackStreamSelection(audioStreamID: 5, subtitleStreamID: 0),
            ])
            #expect(await gate.serverSelection == TrackStreamSelection(audioStreamID: 5, subtitleStreamID: 0))
            #expect(session.serverPersistence == .confirmed(TrackStreamSelection(audioStreamID: 5, subtitleStreamID: 0)))
            #expect(reloads.count == 1)
            #expect(reloads.first?.0 == .p720)
            #expect(reloads.first?.1 == baseline)
        }

        try await verifyFallbackAndReassert(viaMetadataSync: false)
        try await verifyFallbackAndReassert(viaMetadataSync: true)
    }

    @Test func switchingFromDTSAudioRemuxBackToSupportedAACRestoresDirectPlay() async throws {
        let item = try Fixtures.makeTestItem(
            ratingKey: "910",
            partID: 9101,
            title: "DTS To AAC Restore Movie",
            audioCodec: "aac",
            streams: [
                ["id": 5, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng"],
                ["id": 7, "streamType": 2, "codec": "dts", "language": "French", "languageCode": "fra", "selected": true],
            ]
        )
        let englishAAC = try #require(item.audioStreams.first(where: { $0.id == 5 }))
        let frenchDTS = try #require(item.audioStreams.first(where: { $0.id == 7 }))

        // 1. Initial plan starts HLS audio remux for selected French DTS 7 even though aggregate audioCodec == "aac".
        let initialIntent = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: item,
            decoder: .avFoundation,
            offsetSeconds: 0,
            viewport: (1920, 1080),
            selectedAudio: frenchDTS
        )
        #expect(initialIntent.transcodeSessionID != nil)

        let session = PlayerTrackSession(quality: .original)
        session.resetForItem(item, hasActiveTranscodeSession: true)
        #expect(session.selectedAudioID == 7)

        // 2. While transcoding HLS, AVPlayer only exposes the single transcoded French track (not English 5).
        // Selecting English AAC 5 must clear forceHLSAudioRemux and reload back to Direct Play!
        let gate = PersistGate(initialServerSelection: TrackStreamSelection(audioStreamID: 7, subtitleStreamID: 0))
        var reloadedStates: [TrackSwitchState] = []
        let maybeSwitch = session.selectAudioStream(
            5,
            in: item,
            nativeAudioTracks: [
                MediaTrackDescriptor(id: "hls-audio-0", index: 0, displayName: "French", languageCode: "fr"),
            ],
            nativeSubtitleTracks: [],
            serverName: "Home PMS",
            partID: 9101,
            decoder: .avFoundation,
            isTranscoding: { true },
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 25_000, autoplay: true) },
            onReload: { state, _ in reloadedStates.append(state) }
        )
        let switchTask = try #require(maybeSwitch)
        await gate.waitForReceivedCount(1)
        await gate.finishNext(with: .success(()))

        let expectedDirectState = TrackSwitchState(
            selectedAudioID: 5,
            selectedSubtitleID: nil,
            isBurningSubtitles: false,
            subtitleDeliveryMode: nil,
            forceHLSAudioRemux: false
        )
        #expect(await switchTask.value == .reloadRequired(
            state: expectedDirectState,
            snapshot: LivePlaybackSnapshot(positionMs: 25_000, autoplay: true)
        ))
        #expect(reloadedStates == [expectedDirectState])
        #expect(!session.forceHLSAudioRemux)

        let restoredIntent = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: item,
            decoder: .avFoundation,
            offsetSeconds: 25,
            viewport: (1920, 1080),
            quality: session.quality,
            burnSubtitles: session.isBurningSubtitles,
            subtitleMode: session.subtitleDeliveryMode,
            selectedAudio: englishAAC,
            forceHLSAudioRemux: session.forceHLSAudioRemux
        )
        guard case let .direct(url, media, container) = restoredIntent else {
            Issue.record("expected Direct Play after switching back to English AAC 5, got \(restoredIntent)")
            return
        }
        #expect(url.path == "/library/parts/9101/file")
        #expect(media == .video && container == "mp4")
    }

    @Test func directPlayUnmatchedAudioFallbackFiresOncePersistsAcrossQualityReloadAndResetsOnNewItem() async throws {
        func query(_ url: URL) -> [String: String] {
            let items = URLComponents(url: url, resolvingAgainstBaseURL: false)?.queryItems ?? []
            return Dictionary(items.map { ($0.name, $0.value ?? "") }, uniquingKeysWith: { _, last in last })
        }

        let item = try Fixtures.makeTestItem(
            ratingKey: "911",
            partID: 9102,
            title: "Unmatched Direct Play Audio Movie",
            audioCodec: "aac",
            streams: [
                ["id": 5, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng"],
                ["id": 7, "streamType": 2, "codec": "aac", "language": "French", "languageCode": "fra", "selected": true],
            ]
        )
        let frenchStream = try #require(item.audioStreams.first(where: { $0.id == 7 }))
        let onlyEnglishAV = [
            MediaTrackDescriptor(id: "av-audio-0", index: 0, displayName: "English", languageCode: "en"),
        ]

        let session = PlayerTrackSession(quality: .original)
        var latestVisible = session.visibleState
        var reloads: [(PlaybackQuality, TrackSwitchState)] = []
        session.onVisibleStateChanged = { latestVisible = $0 }
        session.resetForItem(item)
        session.beginLoad()

        // 1. Before tracks finish loading, evaluateAudioTracks must NOT trigger fallback or populate unmatched sets.
        let preLoad = session.evaluateAudioTracks(
            plexAudioStreams: item.audioStreams,
            nativeAudioTracks: onlyEnglishAV,
            selectedNativeAudioIDs: ["av-audio-0"],
            hasActiveTranscodeSession: false,
            isLocalFile: false,
            canTriggerAudioRemuxFallback: true
        )
        #expect(preLoad == .none)
        #expect(session.unmatchedAudioIDs.isEmpty)
        #expect(session.attemptedAudioFallbackIDs.isEmpty)

        // 2. onTracksLoaded fires with only English (av-audio-0) while selected Plex audio is French 7 -> one-shot fallback!
        session.markTracksLoaded()
        let firstAction = session.evaluateAudioTracks(
            plexAudioStreams: item.audioStreams,
            nativeAudioTracks: onlyEnglishAV,
            selectedNativeAudioIDs: ["av-audio-0"],
            hasActiveTranscodeSession: false,
            isLocalFile: false,
            canTriggerAudioRemuxFallback: true
        )
        #expect(firstAction == .triggerAudioRemuxFallback(audioID: 7))
        #expect(session.unmatchedAudioIDs == [7])
        #expect(session.attemptedAudioFallbackIDs == [7])

        // 3. Firing onTracksLoaded again MUST NOT loop (guarded by attemptedAudioFallbackIDs).
        let repeatedAction = session.evaluateAudioTracks(
            plexAudioStreams: item.audioStreams,
            nativeAudioTracks: onlyEnglishAV,
            selectedNativeAudioIDs: ["av-audio-0"],
            hasActiveTranscodeSession: false,
            isLocalFile: false,
            canTriggerAudioRemuxFallback: true
        )
        #expect(repeatedAction == .none)

        // 4. Execute one-shot HLS audio-remux barrier -> sets forceHLSAudioRemux = true and reloads into HLS directStream=1.
        let gate = PersistGate(initialServerSelection: TrackStreamSelection(audioStreamID: 7, subtitleStreamID: 0))
        let fallbackTask = session.triggerOneShotAudioRemuxFallback(
            for: item,
            audioID: 7,
            serverName: "Home PMS",
            activeItem: { item },
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 12_000, autoplay: true) },
            onReload: { state, _ in reloads.append((session.quality, state)) }
        )
        let expectedRemuxState = TrackSwitchState(
            selectedAudioID: 7,
            selectedSubtitleID: nil,
            isBurningSubtitles: false,
            subtitleDeliveryMode: nil,
            forceHLSAudioRemux: true
        )
        #expect(await fallbackTask.value == .executed(
            state: expectedRemuxState,
            snapshot: LivePlaybackSnapshot(positionMs: 12_000, autoplay: true)
        ))
        #expect(session.forceHLSAudioRemux)
        #expect(latestVisible.forceHLSAudioRemux)
        #expect(reloads.count == 1)

        let remuxIntent = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: item,
            decoder: .avFoundation,
            offsetSeconds: 12,
            viewport: (1920, 1080),
            quality: session.quality,
            selectedAudio: frenchStream,
            forceHLSAudioRemux: session.forceHLSAudioRemux
        )
        guard case let .hls(remuxURL, _, _, _) = remuxIntent else {
            Issue.record("expected HLS audio remux after fallback, got \(remuxIntent)")
            return
        }
        #expect(query(remuxURL)["directPlay"] == "0")
        #expect(query(remuxURL)["directStream"] == "1")
        #expect(query(remuxURL)["subtitles"] == "none")

        // 5. Quality reload Original -> 720p -> Original preserves unmatchedAudioIDs and keeps forceHLSAudioRemux = true!
        session.beginLoad()
        let maybe720 = session.setQuality(
            .p720,
            for: item,
            isVideoPresentation: true,
            serverName: "Home PMS",
            activeItem: { item },
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 15_000, autoplay: true) },
            onReload: { state, _ in reloads.append((session.quality, state)) }
        )
        let barrier720 = try #require(maybe720)
        #expect(await barrier720.value == .executed(
            state: expectedRemuxState,
            snapshot: LivePlaybackSnapshot(positionMs: 15_000, autoplay: true)
        ))
        session.beginLoad()

        let maybeOriginal = session.setQuality(
            .original,
            for: item,
            isVideoPresentation: true,
            serverName: "Home PMS",
            activeItem: { item },
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 18_000, autoplay: true) },
            onReload: { state, _ in reloads.append((session.quality, state)) }
        )
        let barrierOriginal = try #require(maybeOriginal)
        #expect(await barrierOriginal.value == .executed(
            state: expectedRemuxState,
            snapshot: LivePlaybackSnapshot(positionMs: 18_000, autoplay: true)
        ))
        #expect(session.forceHLSAudioRemux)
        #expect(session.unmatchedAudioIDs == [7])

        let originalIntentAfter720 = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: item,
            decoder: .avFoundation,
            offsetSeconds: 18,
            viewport: (1920, 1080),
            quality: .original,
            selectedAudio: frenchStream,
            forceHLSAudioRemux: session.forceHLSAudioRemux
        )
        guard case let .hls(preservedURL, _, _, _) = originalIntentAfter720 else {
            Issue.record("expected HLS audio remux preserved across 720p -> Original, got \(originalIntentAfter720)")
            return
        }
        #expect(query(preservedURL)["directPlay"] == "0")
        #expect(query(preservedURL)["directStream"] == "1")

        // 6. Resetting for a new item clears unmatchedAudioIDs, attemptedAudioFallbackIDs, and forceHLSAudioRemux.
        let newItem = try Fixtures.makeTestItem(
            ratingKey: "912",
            partID: 9103,
            title: "Next Movie",
            audioCodec: "aac",
            streams: [
                ["id": 5, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng"],
                ["id": 7, "streamType": 2, "codec": "aac", "language": "French", "languageCode": "fra", "selected": true],
            ]
        )
        session.resetForItem(newItem)
        #expect(session.unmatchedAudioIDs.isEmpty)
        #expect(session.attemptedAudioFallbackIDs.isEmpty)
        #expect(!session.forceHLSAudioRemux)

        session.beginLoad()
        session.markTracksLoaded()
        let freshAction = session.evaluateAudioTracks(
            plexAudioStreams: newItem.audioStreams,
            nativeAudioTracks: onlyEnglishAV,
            selectedNativeAudioIDs: ["av-audio-0"],
            hasActiveTranscodeSession: false,
            isLocalFile: false,
            canTriggerAudioRemuxFallback: true
        )
        #expect(freshAction == .triggerAudioRemuxFallback(audioID: 7))

        // 7. Offline / local file playback never loops or attempts server fallback; emits unavailableNatively notice once.
        let offlineSession = PlayerTrackSession(quality: .original)
        var capturedNotice: PlayerTrackNotice?
        offlineSession.onNotice = { capturedNotice = $0 }
        offlineSession.resetForItem(item, isLocalFile: true)
        offlineSession.beginLoad()
        offlineSession.markTracksLoaded()

        let localAction1 = offlineSession.evaluateAudioTracks(
            plexAudioStreams: item.audioStreams,
            nativeAudioTracks: onlyEnglishAV,
            selectedNativeAudioIDs: ["av-audio-0"],
            hasActiveTranscodeSession: false,
            isLocalFile: true,
            canTriggerAudioRemuxFallback: false
        )
        guard case let .unavailableNatively(unavailableID, unavailableLabel) = localAction1 else {
            Issue.record("expected .unavailableNatively for local file with missing audio, got \(localAction1)")
            return
        }
        #expect(unavailableID == 7)
        #expect(unavailableLabel.contains("French"))
        #expect(offlineSession.attemptedAudioFallbackIDs.isEmpty)

        offlineSession.reportUnavailableNativeAudio(for: item, audioID: unavailableID, streamLabel: unavailableLabel)
        #expect(capturedNotice?.userMessage.contains("not available natively") == true)

        let localAction2 = offlineSession.evaluateAudioTracks(
            plexAudioStreams: item.audioStreams,
            nativeAudioTracks: onlyEnglishAV,
            selectedNativeAudioIDs: ["av-audio-0"],
            hasActiveTranscodeSession: false,
            isLocalFile: true,
            canTriggerAudioRemuxFallback: false
        )
        #expect(localAction2 == .none)
    }

    @Test func failedBarrierReconciliationOnAudioFallbackPreservesPlaybackEmitsNoticeAndNeverLoops() async throws {
        let item = try Fixtures.makeTestItem(
            ratingKey: "913",
            partID: 9104,
            title: "Audio Fallback Reconcile Failure Movie",
            audioCodec: "aac",
            streams: [
                ["id": 5, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng"],
                ["id": 7, "streamType": 2, "codec": "aac", "language": "French", "languageCode": "fra", "selected": true],
            ]
        )
        let onlyEnglishAV = [
            MediaTrackDescriptor(id: "av-audio-0", index: 0, displayName: "English", languageCode: "en"),
        ]
        let reconcileError = PlexError.httpStatus(
            operation: "Select media streams for part 9104",
            url: "https://server.plex.direct/library/parts/9104",
            status: 503
        )
        let dropError = PlexError.transport(
            operation: "Select media streams for part 9104",
            url: "https://server.plex.direct/library/parts/9104",
            reason: "The network connection was lost."
        )

        let session = PlayerTrackSession(quality: .original)
        var latestVisible = session.visibleState
        var notices: [PlayerTrackNotice] = []
        var reloadCount = 0
        session.onVisibleStateChanged = { latestVisible = $0 }
        session.onNotice = { notices.append($0) }
        session.resetForItem(item)
        session.beginLoad()
        session.markTracksLoaded()

        let baseline = TrackSwitchState(selectedAudioID: 7, selectedSubtitleID: nil)
        let gate = PersistGate(initialServerSelection: TrackStreamSelection(audioStreamID: 7, subtitleStreamID: 0))

        // 1. Simulate a dropped audio switch to 5 so serverPersistence becomes .unknown (forcing barrier reconciliation).
        let maybeDroppedSwitch = session.selectAudioStream(
            5,
            in: item,
            nativeAudioTracks: onlyEnglishAV,
            nativeSubtitleTracks: [],
            serverName: "Home PMS",
            partID: 9104,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 10_000, autoplay: true) },
            onReload: { _, _ in reloadCount += 1 }
        )
        let droppedSwitch = try #require(maybeDroppedSwitch)
        await gate.waitForReceivedCount(1)
        await gate.finishNext(with: .failure(dropError), appliedOnServer: true)
        #expect(await droppedSwitch.value == .failed(rolledBackTo: baseline, error: dropError, restoreError: nil))
        #expect(session.serverPersistence == .unknown)
        #expect(reloadCount == 0)

        // 2. Direct Play tracks load with only English exposed -> triggers one-shot audio remux fallback for French 7.
        let action = session.evaluateAudioTracks(
            plexAudioStreams: item.audioStreams,
            nativeAudioTracks: onlyEnglishAV,
            selectedNativeAudioIDs: ["av-audio-0"],
            hasActiveTranscodeSession: false,
            isLocalFile: false,
            canTriggerAudioRemuxFallback: true
        )
        #expect(action == .triggerAudioRemuxFallback(audioID: 7))
        #expect(session.attemptedAudioFallbackIDs == [7])

        // 3. Barrier reconciliation PUT(7, 0) fails -> preserves playback (0 reloads), rolls back visible state, emits notice,
        //    and invokes onReconciliationFailed so subtitle evaluation still runs on the current load.
        var reconciliationFailedCallbackCount = 0
        let fallbackBarrier = session.triggerOneShotAudioRemuxFallback(
            for: item,
            audioID: 7,
            serverName: "Home PMS",
            activeItem: { item },
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 11_000, autoplay: true) },
            onReload: { _, _ in reloadCount += 1 },
            onReconciliationFailed: { barrierGeneration in
                guard session.generation == barrierGeneration else { return }
                reconciliationFailedCallbackCount += 1
            }
        )
        await gate.waitForReceivedCount(2)
        await gate.finishNext(with: .failure(reconcileError))

        #expect(await fallbackBarrier.value == .reconciliationFailed(rolledBackTo: baseline, error: reconcileError))
        #expect(reconciliationFailedCallbackCount == 1)
        #expect(reloadCount == 0)
        #expect(!session.forceHLSAudioRemux)
        #expect(session.committedState == baseline)
        #expect(latestVisible == PlayerVisibleTrackState(trackState: baseline, quality: .original, pendingQuality: nil))
        #expect(notices.last?.error == reconcileError)
        #expect(notices.last?.userMessage.contains("not available natively") == true)
        #expect(notices.last?.userMessage.contains("Existing playback was kept") == true)

        // 4. Subsequent onTracksLoaded evaluation for audio 7 must NOT loop.
        let afterFailureAction = session.evaluateAudioTracks(
            plexAudioStreams: item.audioStreams,
            nativeAudioTracks: onlyEnglishAV,
            selectedNativeAudioIDs: ["av-audio-0"],
            hasActiveTranscodeSession: false,
            isLocalFile: false,
            canTriggerAudioRemuxFallback: true
        )
        #expect(afterFailureAction == .none)
        #expect(await gate.received == [
            TrackStreamSelection(audioStreamID: 5, subtitleStreamID: 0),
            TrackStreamSelection(audioStreamID: 7, subtitleStreamID: 0),
        ])
    }

    @Test func twoToOneSameLanguageEnglishAudioNeverCollidesAndTriggersOneShotRemuxFallback() async throws {
        func query(_ url: URL) -> [String: String] {
            let items = URLComponents(url: url, resolvingAgainstBaseURL: false)?.queryItems ?? []
            return Dictionary(items.map { ($0.name, $0.value ?? "") }, uniquingKeysWith: { _, last in last })
        }

        // Exact 2-to-1 English reproducer: Plex has two English AAC streams (5 and 7, selected 7),
        // while AVPlayer exposes ONLY ONE native English option (native-0).
        let item = try Fixtures.makeTestItem(
            ratingKey: "914",
            partID: 9105,
            title: "Dual English Audio Reproducer",
            audioCodec: "aac",
            streams: [
                ["id": 5, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng", "displayTitle": "English"],
                ["id": 7, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng", "displayTitle": "English", "selected": true],
            ]
        )
        let stream5 = try #require(item.audioStreams.first(where: { $0.id == 5 }))
        let stream7 = try #require(item.audioStreams.first(where: { $0.id == 7 }))
        let singleNativeEnglish = [
            MediaTrackDescriptor(id: "native-0", index: 0, displayName: "English", languageCode: "en"),
        ]

        // Ordinal 0 (stream 5) matches native-0; ordinal 1 (stream 7) returns nil and NEVER steals native-0!
        #expect(MediaStreamMatcher.match(stream: stream5, in: singleNativeEnglish, plexStreams: item.audioStreams)?.id == "native-0")
        #expect(MediaStreamMatcher.match(stream: stream7, in: singleNativeEnglish, plexStreams: item.audioStreams) == nil)

        // Disambiguator guards: when a native track explicitly identifies commentary or channel layout,
        // only the uniquely matching Plex stream claims it and the other returns nil (zero collisions).
        let commentaryStreams = [
            MediaStream(id: 5, streamType: 2, codec: "aac", language: "English", languageCode: "eng", displayTitle: "English", channels: 6),
            MediaStream(id: 7, streamType: 2, codec: "aac", language: "English", languageCode: "eng", displayTitle: "English (Commentary)", title: "Commentary", channels: 2),
        ]
        let nativeCommentaryOnly = [
            MediaTrackDescriptor(id: "native-0", index: 0, displayName: "English - Commentary", languageCode: "en"),
        ]
        #expect(MediaStreamMatcher.match(stream: commentaryStreams[1], in: nativeCommentaryOnly, plexStreams: commentaryStreams)?.id == "native-0")
        #expect(MediaStreamMatcher.match(stream: commentaryStreams[0], in: nativeCommentaryOnly, plexStreams: commentaryStreams) == nil)

        let channelStreams = [
            MediaStream(id: 5, streamType: 2, codec: "aac", language: "English", languageCode: "eng", channels: 6),
            MediaStream(id: 7, streamType: 2, codec: "aac", language: "English", languageCode: "eng", channels: 2),
        ]
        let nativeStereoOnly = [
            MediaTrackDescriptor(id: "native-0", index: 0, displayName: "English Stereo", languageCode: "en"),
        ]
        #expect(MediaStreamMatcher.match(stream: channelStreams[1], in: nativeStereoOnly, plexStreams: channelStreams)?.id == "native-0")
        #expect(MediaStreamMatcher.match(stream: channelStreams[0], in: nativeStereoOnly, plexStreams: channelStreams) == nil)

        // PlayerTrackSession + DirectPlaySubtitleFallback detect stream 7 as unmatched and trigger one-shot HLS remux.
        let session = PlayerTrackSession(quality: .original)
        var reloads: [TrackSwitchState] = []
        session.resetForItem(item)
        session.beginLoad()
        session.markTracksLoaded()

        let firstAction = session.evaluateAudioTracks(
            plexAudioStreams: item.audioStreams,
            nativeAudioTracks: singleNativeEnglish,
            selectedNativeAudioIDs: ["native-0"],
            hasActiveTranscodeSession: false,
            isLocalFile: false,
            canTriggerAudioRemuxFallback: true
        )
        #expect(firstAction == .triggerAudioRemuxFallback(audioID: 7))
        #expect(session.unmatchedAudioIDs == [7])
        #expect(session.attemptedAudioFallbackIDs == [7])

        // Re-evaluating does not loop.
        let repeatAction = session.evaluateAudioTracks(
            plexAudioStreams: item.audioStreams,
            nativeAudioTracks: singleNativeEnglish,
            selectedNativeAudioIDs: ["native-0"],
            hasActiveTranscodeSession: false,
            isLocalFile: false,
            canTriggerAudioRemuxFallback: true
        )
        #expect(repeatAction == .none)

        let fallbackTask = session.triggerOneShotAudioRemuxFallback(
            for: item,
            audioID: 7,
            serverName: "Home PMS",
            activeItem: { item },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 8_000, autoplay: true) },
            onReload: { state, _ in reloads.append(state) }
        )
        let expectedRemux = TrackSwitchState(
            selectedAudioID: 7,
            selectedSubtitleID: nil,
            isBurningSubtitles: false,
            subtitleDeliveryMode: nil,
            forceHLSAudioRemux: true
        )
        #expect(await fallbackTask.value == .executed(
            state: expectedRemux,
            snapshot: LivePlaybackSnapshot(positionMs: 8_000, autoplay: true)
        ))
        #expect(reloads == [expectedRemux])

        let remuxIntent = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: item,
            decoder: .avFoundation,
            offsetSeconds: 8,
            viewport: (1920, 1080),
            quality: session.quality,
            selectedAudio: stream7,
            forceHLSAudioRemux: session.forceHLSAudioRemux
        )
        guard case let .hls(remuxURL, _, _, _) = remuxIntent else {
            Issue.record("expected HLS audio remux for unmatched second English AAC stream, got \(remuxIntent)")
            return
        }
        #expect(query(remuxURL)["directPlay"] == "0")
        #expect(query(remuxURL)["directStream"] == "1")
        #expect(query(remuxURL)["directStreamAudio"] == "0")
    }

    @Test func completedLoadWithEmptyNativeAudioTracksTriggersOneShotRemuxAndResetsOnNewItem() throws {
        let item = try Fixtures.makeTestItem(
            ratingKey: "915",
            partID: 9106,
            title: "Empty Native Audio Load Movie",
            audioCodec: "aac",
            streams: [
                ["id": 5, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng"],
                ["id": 7, "streamType": 2, "codec": "aac", "language": "French", "languageCode": "fra", "selected": true],
            ]
        )

        let session = PlayerTrackSession(quality: .original)
        session.resetForItem(item)
        session.beginLoad()

        // 1. Before onTracksLoaded completes, an empty native audio list must NOT trigger fallback.
        let beforeLoad = session.evaluateAudioTracks(
            plexAudioStreams: item.audioStreams,
            nativeAudioTracks: [],
            selectedNativeAudioIDs: [],
            hasActiveTranscodeSession: false,
            isLocalFile: false,
            canTriggerAudioRemuxFallback: true
        )
        #expect(beforeLoad == .none)
        #expect(session.unmatchedAudioIDs.isEmpty)
        #expect(session.attemptedAudioFallbackIDs.isEmpty)

        // 2. Once onTracksLoaded completes with nativeAudioTracks == [] and selected audio 7 -> triggers one-shot fallback.
        session.markTracksLoaded()
        let firstAction = session.evaluateAudioTracks(
            plexAudioStreams: item.audioStreams,
            nativeAudioTracks: [],
            selectedNativeAudioIDs: [],
            hasActiveTranscodeSession: false,
            isLocalFile: false,
            canTriggerAudioRemuxFallback: true
        )
        #expect(firstAction == .triggerAudioRemuxFallback(audioID: 7))
        #expect(session.unmatchedAudioIDs == [7])
        #expect(session.attemptedAudioFallbackIDs == [7])

        // 3. Subsequent evaluation on the same item must NOT loop.
        let secondAction = session.evaluateAudioTracks(
            plexAudioStreams: item.audioStreams,
            nativeAudioTracks: [],
            selectedNativeAudioIDs: [],
            hasActiveTranscodeSession: false,
            isLocalFile: false,
            canTriggerAudioRemuxFallback: true
        )
        #expect(secondAction == .none)

        // 4. Switching to a new item resets fallback state so an empty load on the new item triggers once cleanly.
        let nextItem = try Fixtures.makeTestItem(
            ratingKey: "916",
            partID: 9107,
            title: "Next Empty Native Audio Movie",
            audioCodec: "aac",
            streams: [
                ["id": 7, "streamType": 2, "codec": "aac", "language": "French", "languageCode": "fra", "selected": true],
            ]
        )
        session.resetForItem(nextItem)
        #expect(session.unmatchedAudioIDs.isEmpty)
        #expect(session.attemptedAudioFallbackIDs.isEmpty)

        session.beginLoad()
        session.markTracksLoaded()
        let nextItemAction = session.evaluateAudioTracks(
            plexAudioStreams: nextItem.audioStreams,
            nativeAudioTracks: [],
            selectedNativeAudioIDs: [],
            hasActiveTranscodeSession: false,
            isLocalFile: false,
            canTriggerAudioRemuxFallback: true
        )
        #expect(nextItemAction == .triggerAudioRemuxFallback(audioID: 7))

        // 5. On local files, empty native audio list after load emits .unavailableNatively once (never loops).
        let localSession = PlayerTrackSession(quality: .original)
        localSession.resetForItem(item, isLocalFile: true)
        localSession.beginLoad()
        localSession.markTracksLoaded()
        let localFirst = localSession.evaluateAudioTracks(
            plexAudioStreams: item.audioStreams,
            nativeAudioTracks: [],
            selectedNativeAudioIDs: [],
            hasActiveTranscodeSession: false,
            isLocalFile: true,
            canTriggerAudioRemuxFallback: false
        )
        guard case let .unavailableNatively(audioID, label) = localFirst else {
            Issue.record("expected .unavailableNatively for local file with empty native audio tracks, got \(localFirst)")
            return
        }
        #expect(audioID == 7)
        #expect(label.contains("French"))
        #expect(localSession.attemptedAudioFallbackIDs.isEmpty)

        let localSecond = localSession.evaluateAudioTracks(
            plexAudioStreams: item.audioStreams,
            nativeAudioTracks: [],
            selectedNativeAudioIDs: [],
            hasActiveTranscodeSession: false,
            isLocalFile: true,
            canTriggerAudioRemuxFallback: false
        )
        #expect(localSecond == .none)
    }

    @Test func audioRemuxReconciliationFailureSubtitleRecoveryGenerationGuard() async throws {
        // Real production guard pattern: PlayerTrackSession + real TrackSwitchCoordinator +
        // simulated HTTP 503 reconciliation failure with an active embedded mov_text subtitle.
        let item = try Fixtures.makeTestItem(
            ratingKey: "917",
            partID: 9108,
            title: "Subtitle Recovery Generation Guard Movie",
            audioCodec: "aac",
            streams: [
                ["id": 5, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng"],
                ["id": 7, "streamType": 2, "codec": "aac", "language": "French", "languageCode": "fra", "selected": true],
                ["id": 20, "streamType": 3, "codec": "mov_text", "language": "English", "languageCode": "eng", "selected": true],
            ]
        )
        let onlyEnglishAV = [
            MediaTrackDescriptor(id: "av-audio-0", index: 0, displayName: "English", languageCode: "en"),
        ]
        let nativeSubtitles = [
            MediaTrackDescriptor(id: "av-sub-0", index: 0, displayName: "English", languageCode: "en"),
        ]
        let dropError = PlexError.transport(
            operation: "Select media streams for part 9108",
            url: "https://server.plex.direct/library/parts/9108",
            reason: "The network connection was lost."
        )
        let reconcileError = PlexError.httpStatus(
            operation: "Select media streams for part 9108",
            url: "https://server.plex.direct/library/parts/9108",
            status: 503
        )

        // Part 1: HTTP 503 reconciliation failure without superseding switch MUST run subtitle evaluation
        // using the barrier's post-enqueue generation (never the stale pre-enqueue generation).
        let session = PlayerTrackSession(quality: .original)
        session.resetForItem(item)
        session.beginLoad()
        session.markTracksLoaded()

        let gate = PersistGate(initialServerSelection: TrackStreamSelection(audioStreamID: 7, subtitleStreamID: 20))
        let maybeDropped = session.selectAudioStream(
            5,
            in: item,
            nativeAudioTracks: onlyEnglishAV,
            nativeSubtitleTracks: nativeSubtitles,
            serverName: "Home PMS",
            partID: 9108,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 10_000, autoplay: true) }
        )
        let dropped = try #require(maybeDropped)
        await gate.waitForReceivedCount(1)
        await gate.finishNext(with: .failure(dropError), appliedOnServer: true)
        _ = await dropped.value
        #expect(session.serverPersistence == .unknown)

        let audioAction = session.evaluateAudioTracks(
            plexAudioStreams: item.audioStreams,
            nativeAudioTracks: onlyEnglishAV,
            selectedNativeAudioIDs: ["av-audio-0"],
            hasActiveTranscodeSession: false,
            isLocalFile: false,
            canTriggerAudioRemuxFallback: true
        )
        #expect(audioAction == .triggerAudioRemuxFallback(audioID: 7))

        let preEnqueueGeneration = session.generation
        var receivedBarrierGeneration: UInt64?
        var recoveredSubtitleActions: [DirectPlaySubtitleAction] = []
        let activeRatingKey = item.ratingKey
        let activeServerID = Fixtures.server.machineIdentifier

        let fallbackBarrier = session.triggerOneShotAudioRemuxFallback(
            for: item,
            audioID: 7,
            serverName: "Home PMS",
            activeItem: { item },
            isContextValid: { activeRatingKey == item.ratingKey && activeServerID == Fixtures.server.machineIdentifier },
            reconcilePersist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 11_000, autoplay: true) },
            onReconciliationFailed: { barrierGeneration in
                receivedBarrierGeneration = barrierGeneration
                guard activeRatingKey == item.ratingKey,
                      activeServerID == Fixtures.server.machineIdentifier,
                      session.generation == barrierGeneration
                else { return }
                let subtitleAction = session.evaluateSubtitleTracks(
                    plexSubtitleStreams: item.subtitleStreams,
                    nativeSubtitleTracks: nativeSubtitles,
                    selectedNativeSubtitleIDs: [],
                    hasActiveTranscodeSession: false,
                    canTriggerBurnFallback: true
                )
                recoveredSubtitleActions.append(subtitleAction)
            }
        )
        await gate.waitForReceivedCount(2)
        await gate.finishNext(with: .failure(reconcileError))

        let baseline = TrackSwitchState(selectedAudioID: 7, selectedSubtitleID: 20, subtitleDeliveryMode: nil)
        #expect(await fallbackBarrier.value == .reconciliationFailed(rolledBackTo: baseline, error: reconcileError))
        #expect(receivedBarrierGeneration == session.generation)
        #expect(receivedBarrierGeneration != preEnqueueGeneration)
        #expect(recoveredSubtitleActions == [.selectNativeSubtitle(trackID: "av-sub-0")])

        // Part 2: If a newer track switch supersedes the barrier while the 503 reconciliation is in flight,
        // the subtitle recovery callback MUST be suppressed.
        let supersededSession = PlayerTrackSession(quality: .original)
        supersededSession.resetForItem(item)
        supersededSession.beginLoad()
        supersededSession.markTracksLoaded()

        let gate2 = PersistGate(initialServerSelection: TrackStreamSelection(audioStreamID: 7, subtitleStreamID: 20))
        let maybeDropped2 = supersededSession.selectAudioStream(
            5,
            in: item,
            nativeAudioTracks: onlyEnglishAV,
            nativeSubtitleTracks: nativeSubtitles,
            serverName: "Home PMS",
            partID: 9108,
            persist: { selection throws(PlexError) in try await gate2.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 10_000, autoplay: true) }
        )
        let dropped2 = try #require(maybeDropped2)
        await gate2.waitForReceivedCount(1)
        await gate2.finishNext(with: .failure(dropError), appliedOnServer: true)
        _ = await dropped2.value
        #expect(supersededSession.serverPersistence == .unknown)

        var supersededSubtitleCallbackCount = 0
        let supersededBarrier = supersededSession.triggerOneShotAudioRemuxFallback(
            for: item,
            audioID: 7,
            serverName: "Home PMS",
            activeItem: { item },
            reconcilePersist: { selection throws(PlexError) in try await gate2.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 11_000, autoplay: true) },
            onReconciliationFailed: { barrierGeneration in
                guard supersededSession.generation == barrierGeneration else { return }
                supersededSubtitleCallbackCount += 1
            }
        )
        await gate2.waitForReceivedCount(2)

        // User starts a newer track switch while the 503 reconciliation PUT is still in flight.
        let maybeNewerSwitch = supersededSession.selectAudioStream(
            5,
            in: item,
            nativeAudioTracks: onlyEnglishAV,
            nativeSubtitleTracks: nativeSubtitles,
            serverName: "Home PMS",
            partID: 9108,
            persist: { selection throws(PlexError) in try await gate2.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 12_000, autoplay: true) }
        )
        let newerSwitch = try #require(maybeNewerSwitch)

        // Finish the superseded reconciliation PUT with HTTP 503, then let the newer switch succeed.
        await gate2.finishNext(with: .failure(reconcileError))
        await gate2.waitForReceivedCount(3)
        await gate2.finishNext(with: .success(()))

        #expect(await supersededBarrier.value == .superseded)
        #expect(supersededSubtitleCallbackCount == 0)
        #expect(await newerSwitch.value == .committed(
            state: TrackSwitchState(selectedAudioID: 5, selectedSubtitleID: 20, subtitleDeliveryMode: nil)
        ))
    }

    @Test func assignAudioTracksPrefersNativelySupportedCodecWhenNativeTrackCountIsSmaller() throws {
        // Plex exposes [English DTS (5), English AAC (7, selected)], while AVFoundation drops the
        // unsupported DTS stream and exposes only 1 native "English" track (native-0).
        // Pass 3 must prefer supported codecs so AAC 7 matches native-0 and DTS 5 stays unmatched.
        let item = try Fixtures.makeTestItem(
            ratingKey: "918",
            partID: 9109,
            title: "DTS Plus AAC English Audio Movie",
            audioCodec: "aac",
            streams: [
                ["id": 5, "streamType": 2, "codec": "dca", "language": "English", "languageCode": "eng", "displayTitle": "English"],
                ["id": 7, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng", "displayTitle": "English", "selected": true],
            ]
        )
        let dtsStream = try #require(item.audioStreams.first(where: { $0.id == 5 }))
        let aacStream = try #require(item.audioStreams.first(where: { $0.id == 7 }))
        let singleNativeEnglish = [
            MediaTrackDescriptor(id: "native-0", index: 0, displayName: "English", languageCode: "en"),
        ]

        #expect(MediaStreamMatcher.match(stream: aacStream, in: singleNativeEnglish, plexStreams: item.audioStreams)?.id == "native-0")
        #expect(MediaStreamMatcher.match(stream: dtsStream, in: singleNativeEnglish, plexStreams: item.audioStreams) == nil)

        // Also verify the "dts" codec spelling behaves identically.
        let dtsAliasStreams = [
            MediaStream(id: 5, streamType: 2, codec: "dts", language: "English", languageCode: "eng", displayTitle: "English"),
            MediaStream(id: 7, streamType: 2, codec: "aac", language: "English", languageCode: "eng", displayTitle: "English", selected: true),
        ]
        #expect(MediaStreamMatcher.match(stream: dtsAliasStreams[1], in: singleNativeEnglish, plexStreams: dtsAliasStreams)?.id == "native-0")
        #expect(MediaStreamMatcher.match(stream: dtsAliasStreams[0], in: singleNativeEnglish, plexStreams: dtsAliasStreams) == nil)

        // Direct Play with AAC 7 selected must stay on native-0 with zero audio remux fallback.
        let session = PlayerTrackSession(quality: .original)
        session.resetForItem(item)
        session.beginLoad()
        session.markTracksLoaded()
        let action = session.evaluateAudioTracks(
            plexAudioStreams: item.audioStreams,
            nativeAudioTracks: singleNativeEnglish,
            selectedNativeAudioIDs: ["native-0"],
            hasActiveTranscodeSession: false,
            isLocalFile: false,
            canTriggerAudioRemuxFallback: true
        )
        #expect(action == .none)
        #expect(session.unmatchedAudioIDs.isEmpty)
        #expect(session.attemptedAudioFallbackIDs.isEmpty)
    }

    @Test func fallbackAudioTracksSinglePlayableTrackPreservesDirectPlay() throws {
        let locale = Locale(identifier: "en_US")
        let fallback = MediaTrackDescriptor.fallbackAudioTracks(
            from: [
                RawAudioTrackSnapshot(
                    isPlayable: true,
                    isEnabled: true,
                    extendedLanguageTag: "en",
                    languageCode: "eng"
                ),
            ],
            locale: locale
        )

        #expect(fallback == [
            MediaTrackDescriptor(
                id: "av-audio-track-0",
                index: 0,
                displayName: "English",
                rawDisplayName: "English",
                languageCode: "en",
                isForced: false,
                isSDH: false
            ),
        ])

        // Single playable track with isEnabled == false still falls back to that track;
        // undetermined language falls back to "Audio 1" with nil languageCode.
        let disabledUndFallback = MediaTrackDescriptor.fallbackAudioTracks(
            from: [
                RawAudioTrackSnapshot(
                    isPlayable: true,
                    isEnabled: false,
                    extendedLanguageTag: "und",
                    languageCode: "UND"
                ),
            ],
            locale: locale
        )
        #expect(disabledUndFallback == [
            MediaTrackDescriptor(
                id: "av-audio-track-0",
                index: 0,
                displayName: "Audio 1",
                rawDisplayName: "Audio 1",
                languageCode: nil,
                isForced: false,
                isSDH: false
            ),
        ])

        // Single-track Direct Play MP4 without `.audible` stays Direct Play with zero HLS remux.
        let item = try Fixtures.makeTestItem(
            ratingKey: "919",
            partID: 9110,
            title: "Single Track MP4 Movie",
            audioCodec: "aac",
            streams: [
                ["id": 5, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng", "selected": true],
            ]
        )
        let session = PlayerTrackSession(quality: .original)
        session.resetForItem(item)
        session.beginLoad()
        session.markTracksLoaded()

        let action = session.evaluateAudioTracks(
            plexAudioStreams: item.audioStreams,
            nativeAudioTracks: fallback,
            selectedNativeAudioIDs: Set(fallback.map(\.id)),
            hasActiveTranscodeSession: false,
            isLocalFile: false,
            canTriggerAudioRemuxFallback: true
        )
        #expect(action == .none)
        #expect(!session.forceHLSAudioRemux)
        #expect(session.unmatchedAudioIDs.isEmpty)
        #expect(session.attemptedAudioFallbackIDs.isEmpty)
    }

    @Test func fallbackAudioTracksMultiTrackExposesOnlyEnabledTrackAndTriggersHLSRemuxForSecondary() async throws {
        func query(_ url: URL) -> [String: String] {
            let items = URLComponents(url: url, resolvingAgainstBaseURL: false)?.queryItems ?? []
            return Dictionary(items.map { ($0.name, $0.value ?? "") }, uniquingKeysWith: { _, last in last })
        }

        let locale = Locale(identifier: "en_US")
        let fallback = MediaTrackDescriptor.fallbackAudioTracks(
            from: [
                RawAudioTrackSnapshot(
                    isPlayable: true,
                    isEnabled: true,
                    extendedLanguageTag: "en",
                    languageCode: "eng"
                ),
                RawAudioTrackSnapshot(
                    isPlayable: true,
                    isEnabled: false,
                    extendedLanguageTag: "fr",
                    languageCode: "fra"
                ),
            ],
            locale: locale
        )

        // Never expose non-enabled secondary raw tracks that AVPlayer cannot switch natively.
        #expect(fallback.count == 1)
        #expect(fallback[0].id == "av-audio-track-0")
        #expect(fallback[0].languageCode == "en")

        // Even if multiple raw tracks report isEnabled == true, only the single first enabled track is exposed.
        let bothEnabledFallback = MediaTrackDescriptor.fallbackAudioTracks(
            from: [
                RawAudioTrackSnapshot(isPlayable: true, isEnabled: true, extendedLanguageTag: "en", languageCode: "eng"),
                RawAudioTrackSnapshot(isPlayable: true, isEnabled: true, extendedLanguageTag: "fr", languageCode: "fra"),
            ],
            locale: locale
        )
        #expect(bothEnabledFallback.count == 1)
        #expect(bothEnabledFallback[0].languageCode == "en")

        let item = try Fixtures.makeTestItem(
            ratingKey: "920",
            partID: 9111,
            title: "Multi Track No Audible Group Movie",
            audioCodec: "aac",
            streams: [
                ["id": 5, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng", "selected": true],
                ["id": 7, "streamType": 2, "codec": "aac", "language": "French", "languageCode": "fra"],
            ]
        )
        let englishStream = try #require(item.audioStreams.first(where: { $0.id == 5 }))
        let frenchStream = try #require(item.audioStreams.first(where: { $0.id == 7 }))

        // English matches the single exposed enabled track; French fails native match.
        #expect(MediaStreamMatcher.match(stream: englishStream, in: fallback, plexStreams: item.audioStreams)?.id == "av-audio-track-0")
        #expect(MediaStreamMatcher.match(stream: frenchStream, in: fallback, plexStreams: item.audioStreams) == nil)

        // 1. Playing English stays Direct Play; switching to French cleanly triggers HLS audio remux.
        let session = PlayerTrackSession(quality: .original)
        let gate = PersistGate(initialServerSelection: TrackStreamSelection(audioStreamID: 5, subtitleStreamID: 0))
        var reloads: [TrackSwitchState] = []
        session.resetForItem(item)
        session.beginLoad()
        session.markTracksLoaded()

        let initialAction = session.evaluateAudioTracks(
            plexAudioStreams: item.audioStreams,
            nativeAudioTracks: fallback,
            selectedNativeAudioIDs: Set(fallback.map(\.id)),
            hasActiveTranscodeSession: false,
            isLocalFile: false,
            canTriggerAudioRemuxFallback: true
        )
        #expect(initialAction == .none)

        let maybeSwitchTask = session.selectAudioStream(
            7,
            in: item,
            nativeAudioTracks: fallback,
            nativeSubtitleTracks: [],
            serverName: "Home PMS",
            partID: 9111,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 14_000, autoplay: true) },
            onReload: { state, _ in reloads.append(state) }
        )
        let switchTask = try #require(maybeSwitchTask)
        await gate.waitForReceivedCount(1)
        await gate.finishNext(with: .success(()))

        let expectedRemux = TrackSwitchState(
            selectedAudioID: 7,
            selectedSubtitleID: nil,
            isBurningSubtitles: false,
            subtitleDeliveryMode: nil,
            forceHLSAudioRemux: true
        )
        #expect(await switchTask.value == .reloadRequired(
            state: expectedRemux,
            snapshot: LivePlaybackSnapshot(positionMs: 14_000, autoplay: true)
        ))
        #expect(reloads == [expectedRemux])
        #expect(session.forceHLSAudioRemux)
        #expect(session.unmatchedAudioIDs == [7])

        let remuxIntent = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: item,
            decoder: .avFoundation,
            offsetSeconds: 14,
            viewport: (1920, 1080),
            quality: session.quality,
            selectedAudio: frenchStream,
            forceHLSAudioRemux: session.forceHLSAudioRemux
        )
        guard case let .hls(remuxURL, _, _, _) = remuxIntent else {
            Issue.record("expected HLS audio remux for unswitchable raw French track, got \(remuxIntent)")
            return
        }
        #expect(query(remuxURL)["directPlay"] == "0")
        #expect(query(remuxURL)["directStream"] == "1")
        #expect(query(remuxURL)["directStreamAudio"] == "0")

        // 2. Opening the item with French already selected on Plex triggers one-shot HLS audio remux fallback.
        let frenchSelectedItem = try Fixtures.makeTestItem(
            ratingKey: "921",
            partID: 9112,
            title: "Preselected Secondary Raw Track Movie",
            audioCodec: "aac",
            streams: [
                ["id": 5, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng"],
                ["id": 7, "streamType": 2, "codec": "aac", "language": "French", "languageCode": "fra", "selected": true],
            ]
        )
        let preselectedSession = PlayerTrackSession(quality: .original)
        preselectedSession.resetForItem(frenchSelectedItem)
        preselectedSession.beginLoad()
        preselectedSession.markTracksLoaded()

        let fallbackAction = preselectedSession.evaluateAudioTracks(
            plexAudioStreams: frenchSelectedItem.audioStreams,
            nativeAudioTracks: fallback,
            selectedNativeAudioIDs: Set(fallback.map(\.id)),
            hasActiveTranscodeSession: false,
            isLocalFile: false,
            canTriggerAudioRemuxFallback: true
        )
        #expect(fallbackAction == .triggerAudioRemuxFallback(audioID: 7))
        #expect(preselectedSession.unmatchedAudioIDs == [7])
        #expect(preselectedSession.attemptedAudioFallbackIDs == [7])
    }

    @Test func fallbackAudioTracksPreservesNonZeroSameLanguageTrackIdentity() async throws {
        func query(_ url: URL) -> [String: String] {
            let items = URLComponents(url: url, resolvingAgainstBaseURL: false)?.queryItems ?? []
            return Dictionary(items.map { ($0.name, $0.value ?? "") }, uniquingKeysWith: { _, last in last })
        }

        let locale = Locale(identifier: "en_US")
        // Two same-language English AAC tracks without `.audible`:
        // raw index 0 (Stream 5) is disabled; raw index 1 (Stream 7) is enabled.
        let fallback = MediaTrackDescriptor.fallbackAudioTracks(
            from: [
                RawAudioTrackSnapshot(
                    isPlayable: true,
                    isEnabled: false,
                    extendedLanguageTag: "en",
                    languageCode: "eng"
                ),
                RawAudioTrackSnapshot(
                    isPlayable: true,
                    isEnabled: true,
                    extendedLanguageTag: "en",
                    languageCode: "eng"
                ),
            ],
            locale: locale
        )

        #expect(fallback == [
            MediaTrackDescriptor(
                id: "av-audio-track-1",
                index: 1,
                displayName: "English",
                rawDisplayName: "English",
                languageCode: "en",
                isForced: false,
                isSDH: false
            ),
        ])

        let item = try Fixtures.makeTestItem(
            ratingKey: "922",
            partID: 9113,
            title: "Same Language Secondary Enabled Track Movie",
            audioCodec: "aac",
            streams: [
                ["id": 5, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng", "displayTitle": "English"],
                ["id": 7, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng", "displayTitle": "English", "selected": true],
            ]
        )
        let stream5 = try #require(item.audioStreams.first(where: { $0.id == 5 }))
        let stream7 = try #require(item.audioStreams.first(where: { $0.id == 7 }))

        // Enabled Stream 7 matches raw track 1; disabled Stream 5 must NOT match.
        #expect(MediaStreamMatcher.match(stream: stream7, in: fallback, plexStreams: item.audioStreams)?.id == "av-audio-track-1")
        #expect(MediaStreamMatcher.match(stream: stream5, in: fallback, plexStreams: item.audioStreams) == nil)

        // Out-of-bounds or language-contradicting fallback index returns nil (safe HLS remux fallback).
        let outOfBoundsFallback = [
            MediaTrackDescriptor(id: "av-audio-track-2", index: 2, displayName: "English", languageCode: "en"),
        ]
        #expect(MediaStreamMatcher.match(stream: stream5, in: outOfBoundsFallback, plexStreams: item.audioStreams) == nil)
        #expect(MediaStreamMatcher.match(stream: stream7, in: outOfBoundsFallback, plexStreams: item.audioStreams) == nil)

        let mismatchedLangFallback = [
            MediaTrackDescriptor(id: "av-audio-track-1", index: 1, displayName: "French", languageCode: "fr"),
        ]
        #expect(MediaStreamMatcher.match(stream: stream5, in: mismatchedLangFallback, plexStreams: item.audioStreams) == nil)
        #expect(MediaStreamMatcher.match(stream: stream7, in: mismatchedLangFallback, plexStreams: item.audioStreams) == nil)

        // 1. Direct Play with Stream 7 selected stays Direct Play (no HLS remux).
        let session = PlayerTrackSession(quality: .original)
        let gate = PersistGate(initialServerSelection: TrackStreamSelection(audioStreamID: 7, subtitleStreamID: 0))
        var reloads: [TrackSwitchState] = []
        session.resetForItem(item)
        session.beginLoad()
        session.markTracksLoaded()

        let initialAction = session.evaluateAudioTracks(
            plexAudioStreams: item.audioStreams,
            nativeAudioTracks: fallback,
            selectedNativeAudioIDs: Set(fallback.map(\.id)),
            hasActiveTranscodeSession: false,
            isLocalFile: false,
            canTriggerAudioRemuxFallback: true
        )
        #expect(initialAction == .none)
        #expect(!session.forceHLSAudioRemux)
        #expect(session.unmatchedAudioIDs.isEmpty)

        // Re-selecting enabled Stream 7 matches natively and stays Direct Play (no reload).
        let maybeStayDirectTask = session.selectAudioStream(
            7,
            in: item,
            nativeAudioTracks: fallback,
            nativeSubtitleTracks: [],
            serverName: "Home PMS",
            partID: 9113,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 10_000, autoplay: true) },
            onReload: { state, _ in reloads.append(state) }
        )
        let stayDirectTask = try #require(maybeStayDirectTask)
        await gate.waitForReceivedCount(1)
        await gate.finishNext(with: .success(()))
        #expect(await stayDirectTask.value == .committed(
            state: TrackSwitchState(selectedAudioID: 7, selectedSubtitleID: nil, forceHLSAudioRemux: false)
        ))
        #expect(reloads.isEmpty)
        #expect(!session.forceHLSAudioRemux)

        // 2. Selecting disabled Stream 5 fails native match and triggers HLS remux (`directPlay=0`).
        let maybeSwitchToDisabledTask = session.selectAudioStream(
            5,
            in: item,
            nativeAudioTracks: fallback,
            nativeSubtitleTracks: [],
            serverName: "Home PMS",
            partID: 9113,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 12_000, autoplay: true) },
            onReload: { state, _ in reloads.append(state) }
        )
        let switchToDisabledTask = try #require(maybeSwitchToDisabledTask)
        await gate.waitForReceivedCount(2)
        await gate.finishNext(with: .success(()))

        let expectedRemux = TrackSwitchState(
            selectedAudioID: 5,
            selectedSubtitleID: nil,
            isBurningSubtitles: false,
            subtitleDeliveryMode: nil,
            forceHLSAudioRemux: true
        )
        #expect(await switchToDisabledTask.value == .reloadRequired(
            state: expectedRemux,
            snapshot: LivePlaybackSnapshot(positionMs: 12_000, autoplay: true)
        ))
        #expect(reloads == [expectedRemux])
        #expect(session.forceHLSAudioRemux)
        #expect(session.unmatchedAudioIDs == [5])

        let remuxIntent = try PlaybackPlanner.plan(
            identity: Fixtures.identity,
            server: Fixtures.server,
            item: item,
            decoder: .avFoundation,
            offsetSeconds: 12,
            viewport: (1920, 1080),
            quality: session.quality,
            selectedAudio: stream5,
            forceHLSAudioRemux: session.forceHLSAudioRemux
        )
        guard case let .hls(remuxURL, _, _, _) = remuxIntent else {
            Issue.record("expected HLS audio remux for disabled raw Stream 5, got \(remuxIntent)")
            return
        }
        #expect(query(remuxURL)["directPlay"] == "0")
        #expect(query(remuxURL)["directStream"] == "1")
        #expect(query(remuxURL)["directStreamAudio"] == "0")

        // 3. Opening the item with disabled Stream 5 preselected on Plex triggers one-shot HLS remux fallback.
        let stream5SelectedItem = try Fixtures.makeTestItem(
            ratingKey: "923",
            partID: 9114,
            title: "Preselected Disabled Raw Track Movie",
            audioCodec: "aac",
            streams: [
                ["id": 5, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng", "displayTitle": "English", "selected": true],
                ["id": 7, "streamType": 2, "codec": "aac", "language": "English", "languageCode": "eng", "displayTitle": "English"],
            ]
        )
        let preselectedSession = PlayerTrackSession(quality: .original)
        preselectedSession.resetForItem(stream5SelectedItem)
        preselectedSession.beginLoad()
        preselectedSession.markTracksLoaded()

        let fallbackAction = preselectedSession.evaluateAudioTracks(
            plexAudioStreams: stream5SelectedItem.audioStreams,
            nativeAudioTracks: fallback,
            selectedNativeAudioIDs: Set(fallback.map(\.id)),
            hasActiveTranscodeSession: false,
            isLocalFile: false,
            canTriggerAudioRemuxFallback: true
        )
        #expect(fallbackAction == .triggerAudioRemuxFallback(audioID: 5))
        #expect(preselectedSession.unmatchedAudioIDs == [5])
        #expect(preselectedSession.attemptedAudioFallbackIDs == [5])
    }

    @Test func fallbackAudioTracksSkipsUnplayableEnabledTrackAndPicksPlayableTrack() throws {
        let locale = Locale(identifier: "en_US")

        // Unplayable enabled track followed by playable disabled track -> picks the playable track at raw index 1.
        let firstPlayableFallback = MediaTrackDescriptor.fallbackAudioTracks(
            from: [
                RawAudioTrackSnapshot(
                    isPlayable: false,
                    isEnabled: true,
                    extendedLanguageTag: "en",
                    languageCode: "eng"
                ),
                RawAudioTrackSnapshot(
                    isPlayable: true,
                    isEnabled: false,
                    extendedLanguageTag: "fr",
                    languageCode: "fra"
                ),
            ],
            locale: locale
        )
        #expect(firstPlayableFallback == [
            MediaTrackDescriptor(
                id: "av-audio-track-1",
                index: 1,
                displayName: "French",
                rawDisplayName: "French",
                languageCode: "fr",
                isForced: false,
                isSDH: false
            ),
        ])

        // Unplayable enabled track, then playable disabled track, then playable enabled track -> picks the playable enabled track at raw index 2.
        let enabledPlayableFallback = MediaTrackDescriptor.fallbackAudioTracks(
            from: [
                RawAudioTrackSnapshot(isPlayable: false, isEnabled: true, extendedLanguageTag: "en", languageCode: "eng"),
                RawAudioTrackSnapshot(isPlayable: true, isEnabled: false, extendedLanguageTag: "fr", languageCode: "fra"),
                RawAudioTrackSnapshot(isPlayable: true, isEnabled: true, extendedLanguageTag: "ja", languageCode: "jpn"),
            ],
            locale: locale
        )
        #expect(enabledPlayableFallback == [
            MediaTrackDescriptor(
                id: "av-audio-track-2",
                index: 2,
                displayName: "Japanese",
                rawDisplayName: "Japanese",
                languageCode: "ja",
                isForced: false,
                isSDH: false
            ),
        ])

        // Preserved raw index aligns with Plex container stream ordering when an unplayable DTS track precedes playable tracks.
        let item = try Fixtures.makeTestItem(
            ratingKey: "924",
            partID: 9115,
            title: "Unplayable Prefix Raw Track Movie",
            audioCodec: "aac",
            streams: [
                ["id": 5, "streamType": 2, "codec": "dca", "language": "English", "languageCode": "eng"],
                ["id": 6, "streamType": 2, "codec": "aac", "language": "French", "languageCode": "fra"],
                ["id": 7, "streamType": 2, "codec": "aac", "language": "Japanese", "languageCode": "jpn", "selected": true],
            ]
        )
        let dtsStream = try #require(item.audioStreams.first(where: { $0.id == 5 }))
        let frStream = try #require(item.audioStreams.first(where: { $0.id == 6 }))
        let jaStream = try #require(item.audioStreams.first(where: { $0.id == 7 }))
        #expect(MediaStreamMatcher.match(stream: jaStream, in: enabledPlayableFallback, plexStreams: item.audioStreams)?.id == "av-audio-track-2")
        #expect(MediaStreamMatcher.match(stream: frStream, in: enabledPlayableFallback, plexStreams: item.audioStreams) == nil)
        #expect(MediaStreamMatcher.match(stream: dtsStream, in: enabledPlayableFallback, plexStreams: item.audioStreams) == nil)

        // No playable tracks -> empty list.
        let nonePlayable = MediaTrackDescriptor.fallbackAudioTracks(
            from: [
                RawAudioTrackSnapshot(isPlayable: false, isEnabled: true, extendedLanguageTag: "en", languageCode: "eng"),
            ],
            locale: locale
        )
        #expect(nonePlayable.isEmpty)
        #expect(MediaTrackDescriptor.fallbackAudioTracks(from: [], locale: locale).isEmpty)
    }
}
