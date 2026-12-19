import Foundation
@testable import MultiplexCore
import Testing

/// Controlled gate to coordinate deterministic async interleavings without real sleeps.
private actor PersistGate {
    struct Entry {
        let selection: TrackStreamSelection
        let continuation: CheckedContinuation<Result<Void, PlexError>, Never>
    }

    private var activeCount = 0
    private(set) var maxConcurrent = 0
    private(set) var received: [TrackStreamSelection] = []
    private var pending: [Entry] = []
    private var entryWaiters: [(count: Int, continuation: CheckedContinuation<Void, Never>)] = []

    func call(_ selection: TrackStreamSelection) async throws(PlexError) {
        activeCount += 1
        maxConcurrent = max(maxConcurrent, activeCount)
        received.append(selection)
        let result: Result<Void, PlexError> = await withCheckedContinuation { continuation in
            pending.append(Entry(selection: selection, continuation: continuation))
            flushWaiters()
        }
        activeCount -= 1
        switch result {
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

    func finishNext(with result: Result<Void, PlexError> = .success(())) {
        precondition(!pending.isEmpty, "No pending persist call to finish")
        let next = pending.removeFirst()
        next.continuation.resume(returning: result)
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
        #expect(outcome == .failed(rolledBackTo: initial, error: serverError))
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
        let gate = PersistGate()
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

        // 1. Start t1 and wait until its PUT is actively in flight on PMS.
        let t1 = coordinator.submit(
            selection: TrackStreamSelection(subtitleStreamID: 10),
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
            selection: TrackStreamSelection(subtitleStreamID: 11),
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
        #expect(await gate.received == [TrackStreamSelection(subtitleStreamID: 10)])

        // Playback advances while waiting for the in-flight PUT to finish.
        probe.positionMs = 18_750
        probe.autoplay = false
        probe.putFinished = true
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

        // 3. Subsequent track switch chains strictly after the barrier with zero concurrent PUTs.
        let subsOff = TrackSwitchState(selectedAudioID: 1, selectedSubtitleID: nil)
        let t3 = coordinator.submit(
            selection: TrackStreamSelection(subtitleStreamID: 0),
            proposedState: subsOff,
            persist: { selection throws(PlexError) in try await gate.call(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 19_000, autoplay: false) }
        )
        await gate.waitForReceivedCount(2)
        await gate.finishNext(with: .success(()))

        #expect(await t3.value == .reloadRequired(
            state: subsOff,
            snapshot: LivePlaybackSnapshot(positionMs: 19_000, autoplay: false)
        ))
        #expect(await gate.received == [
            TrackStreamSelection(subtitleStreamID: 10),
            TrackStreamSelection(subtitleStreamID: 0),
        ])
        #expect(await gate.maxConcurrent == 1)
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
}
