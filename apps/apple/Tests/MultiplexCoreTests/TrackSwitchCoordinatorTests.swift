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
}
