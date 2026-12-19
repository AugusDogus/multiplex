#if os(iOS) || os(tvOS)
import AVFoundation
import MultiplexCore
import Observation
import os

/// Native AVPlayer backend: Direct Play of Apple-native files, HLS (VOD transcode, audio and
/// Live TV), AirPlay external playback, and SharePlay via `AVPlaybackCoordinator`.
@MainActor
@Observable
public final class AVPlayerPlaybackEngine: PlaybackController {
    public let backend = PlaybackBackend.avFoundation
    public private(set) var state = PlaybackState()
    @ObservationIgnored public var onEnded: (@MainActor () -> Void)?
    @ObservationIgnored public let player = AVPlayer()
    @ObservationIgnored private var timeObserver: Any?
    @ObservationIgnored private var endObserver: (any NSObjectProtocol)?
    @ObservationIgnored private var readyObserver: NSKeyValueObservation?
    @ObservationIgnored private var hdrTask: Task<Void, Never>?
    @ObservationIgnored private var tracksTask: Task<Void, Never>?
    @ObservationIgnored private var audibleGroup: AVMediaSelectionGroup?
    @ObservationIgnored private var legibleGroup: AVMediaSelectionGroup?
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
    }

    private func removeObservers() {
        hdrTask?.cancel()
        hdrTask = nil
        tracksTask?.cancel()
        tracksTask = nil
        audibleGroup = nil
        legibleGroup = nil
        readyObserver?.invalidate()
        readyObserver = nil
        if let timeObserver { player.removeTimeObserver(timeObserver) }
        timeObserver = nil
        if let endObserver { NotificationCenter.default.removeObserver(endObserver) }
        endObserver = nil
    }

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

        let item = AVPlayerItem(url: source.url)
        player.replaceCurrentItem(with: item)
        state = PlaybackState()
        state.status = .loading
        if source.startMs > 0 {
            player.seek(to: CMTime(value: CMTimeValue(source.startMs), timescale: 1000))
        }

        timeObserver = player.addPeriodicTimeObserver(forInterval: CMTime(value: 1, timescale: 4), queue: .main) { [weak self] time in
            MainActor.assumeIsolated { self?.tick(time) }
        }
        readyObserver = item.observe(\.status, options: [.initial, .new]) { [weak self] item, _ in
            let ready = item.status == .readyToPlay
            Task { @MainActor [weak self] in
                guard let self else { return }
                self.state.isReadyToPlay = ready
                if ready { self.refreshMediaTracks() }
            }
        }
        endObserver = NotificationCenter.default.addObserver(
            forName: AVPlayerItem.didPlayToEndTimeNotification,
            object: item,
            queue: .main
        ) { [weak self] _ in
            MainActor.assumeIsolated {
                guard let self else { return }
                self.state.status = .ended
                self.onEnded?()
            }
        }
        if !source.isLive {
            let url = source.url
            hdrTask = Task { [weak self] in
                let isHDR = await Self.containsHDR(url)
                self?.state.isHDR = isHDR
            }
        }
        if autoplay { player.play() }
    }

    public func play() { player.play() }
    public func pause() { player.pause() }

    public func seek(toMs positionMs: UInt64) {
        player.seek(to: CMTime(value: CMTimeValue(positionMs), timescale: 1000), toleranceBefore: .zero, toleranceAfter: .zero)
        state.positionMs = positionMs
        state.sampledAtMs = PlaybackState.clockMs()
    }

    public func setRate(_ rate: Double) {
        player.defaultRate = Float(rate)
        if player.timeControlStatus != .paused { player.rate = Float(rate) }
        state.rate = rate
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

    public func stop() {
        removeObservers()
        player.pause()
        player.defaultRate = 1
        player.replaceCurrentItem(with: nil)
        state = PlaybackState()
    }

    private func refreshMediaTracks() {
        guard let item = player.currentItem else { return }
        tracksTask?.cancel()
        let assetBox = UncheckedSendableBox(value: item.asset)
        tracksTask = Task { [weak self] in
            let groups = await Self.loadMediaGroups(from: assetBox)
            guard !Task.isCancelled, let self, self.player.currentItem === item else { return }
            self.audibleGroup = groups.value.audible
            self.legibleGroup = groups.value.legible
            self.publishTrackOptions(for: item)
        }
    }

    nonisolated private static func loadMediaGroups(
        from assetBox: UncheckedSendableBox<AVAsset>
    ) async -> UncheckedSendableBox<(audible: AVMediaSelectionGroup?, legible: AVMediaSelectionGroup?)> {
        let asset = assetBox.value
        let audible = try? await asset.loadMediaSelectionGroup(for: .audible)
        let legible = try? await asset.loadMediaSelectionGroup(for: .legible)
        return UncheckedSendableBox(value: (audible, legible))
    }

    private func publishTrackOptions(for item: AVPlayerItem) {
        let selection = item.currentMediaSelection
        if let audibleGroup {
            let selected = selection.selectedMediaOption(in: audibleGroup)
            state.audioTracks = audibleGroup.options.enumerated().map { index, option in
                MediaTrackOption(
                    id: "av-audio-\(index)",
                    displayName: option.displayName,
                    languageCode: option.extendedLanguageTag,
                    isSelected: option == selected
                )
            }
        } else {
            state.audioTracks = []
        }

        if let legibleGroup {
            let selected = selection.selectedMediaOption(in: legibleGroup)
            state.subtitleTracks = legibleGroup.options.enumerated().compactMap { index, option in
                // Exclude forced-only tracks only if they have no display name; keep real subtitle tracks.
                MediaTrackOption(
                    id: "av-sub-\(index)",
                    displayName: option.displayName,
                    languageCode: option.extendedLanguageTag,
                    isSelected: option == selected
                )
            }
        } else {
            state.subtitleTracks = []
        }
    }

    private static func trackIndex(from id: String, prefix: String) -> Int? {
        guard id.hasPrefix(prefix) else { return nil }
        return Int(id.dropFirst(prefix.count))
    }

    private func tick(_ time: CMTime) {
        if time.isNumeric, time.seconds.isFinite, time.seconds >= 0 {
            state.positionMs = UInt64(time.seconds * 1000)
            state.sampledAtMs = PlaybackState.clockMs()
        }
        if let duration = player.currentItem?.duration, duration.isNumeric, duration.seconds.isFinite {
            state.durationMs = UInt64(max(0, duration.seconds) * 1000)
        } else {
            state.durationMs = nil
        }
        if player.rate > 0 {
            state.rate = Double(player.rate)
        }
        if case .ended = state.status { return }
        if let error = player.currentItem?.error {
            state.status = .failed("Playback stopped: \(error.localizedDescription). Try again, or pick a lower quality.")
            return
        }
        switch player.timeControlStatus {
        case .playing: state.status = .playing
        case .paused: state.status = .paused
        case .waitingToPlayAtSpecifiedRate: state.status = .loading
        @unknown default: state.status = .loading
        }
    }

    private func activateAudioSession(isAudio: Bool) {
        let session = AVAudioSession.sharedInstance()
        do {
            try session.setCategory(.playback, mode: isAudio ? .default : .moviePlayback, policy: isAudio ? .longFormAudio : .longFormVideo, options: [])
            try session.setActive(true)
        } catch {
            // Playback still works in the foreground; background audio and AirPlay routing may not.
            Self.log.error("Audio session activation failed: \(error.localizedDescription, privacy: .public)")
        }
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
