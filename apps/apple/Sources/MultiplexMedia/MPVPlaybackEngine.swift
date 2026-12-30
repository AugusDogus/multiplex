#if (os(iOS) || os(tvOS)) && canImport(Libmpv)
import Foundation
import Libmpv
import MultiplexCore
import Observation
import QuartzCore

/// The raw libmpv handle. Only ever dereferenced on `MPVCore.queue`, which is what makes the
/// unchecked conformance sound.
struct MPVHandle: @unchecked Sendable {
    let raw: OpaquePointer
}

/// Owns the libmpv handle and serialises every blocking libmpv call (`mpv_command`,
/// `mpv_get_property`, ...) on a dedicated serial queue so none of them run on the main actor.
final class MPVCore: Sendable {
    struct Snapshot: Sendable {
        var positionMs: UInt64?
        var durationMs: UInt64?
        var rate: Double?
        var isHDR = false
        var paused = false
        var ended = false
        /// `paused-for-cache` or `seeking`: mpv is waiting for media data.
        var buffering = false
        var sampledAtMs: UInt64 = 0
    }

    /// libmpv renders into this layer through its `wid`, which is an unretained pointer, so the
    /// core keeps it alive until `mpv_terminate_destroy` has finished. Never touched off main.
    private struct RetainedLayer: @unchecked Sendable {
        let layer: CAMetalLayer
    }

    private let handle: MPVHandle
    private let layer: RetainedLayer
    private let queue = DispatchQueue(label: "gg.multiplex.mpv", qos: .userInitiated)

    init(handle: OpaquePointer, layer: CAMetalLayer) {
        self.handle = MPVHandle(raw: handle)
        self.layer = RetainedLayer(layer: layer)
    }

    deinit {
        // Queued after any pending commands, so the handle is destroyed only once they finish;
        // the render layer is released only after libmpv has stopped drawing into it.
        let handle = handle
        let layer = layer
        queue.async {
            mpv_terminate_destroy(handle.raw)
            withExtendedLifetime(layer) {}
        }
    }

    func setProperty(_ name: String, _ value: String) {
        queue.async { [handle] in _ = mpv_set_property_string(handle.raw, name, value) }
    }

    func command(_ args: [String]) {
        queue.async { [handle] in
            var cArgs: [UnsafePointer<CChar>?] = args.map { UnsafePointer(strdup($0)) }
            cArgs.append(nil)
            defer { for pointer in cArgs { free(UnsafeMutablePointer(mutating: pointer)) } }
            _ = mpv_command(handle.raw, &cArgs)
        }
    }

    func snapshot() async -> Snapshot {
        await withCheckedContinuation { continuation in
            queue.async { [handle] in
                let handle = handle.raw
                var snapshot = Snapshot()
                var position = 0.0
                var duration = 0.0
                var speed = 1.0
                var paused: Int32 = 0
                var eof: Int32 = 0
                var pausedForCache: Int32 = 0
                var seeking: Int32 = 0
                if mpv_get_property(handle, "time-pos", MPV_FORMAT_DOUBLE, &position) >= 0, position.isFinite, position >= 0 {
                    snapshot.positionMs = UInt64(position * 1000)
                    snapshot.sampledAtMs = PlaybackState.clockMs()
                }
                if mpv_get_property(handle, "duration", MPV_FORMAT_DOUBLE, &duration) >= 0, duration.isFinite, duration > 0 {
                    snapshot.durationMs = UInt64(duration * 1000)
                }
                if mpv_get_property(handle, "speed", MPV_FORMAT_DOUBLE, &speed) >= 0 { snapshot.rate = speed }
                if let gamma = mpv_get_property_string(handle, "video-params/gamma") {
                    let value = String(cString: gamma)
                    mpv_free(gamma)
                    snapshot.isHDR = value == "pq" || value == "hlg"
                }
                _ = mpv_get_property(handle, "eof-reached", MPV_FORMAT_FLAG, &eof)
                _ = mpv_get_property(handle, "pause", MPV_FORMAT_FLAG, &paused)
                snapshot.paused = paused != 0
                snapshot.ended = eof != 0
                _ = mpv_get_property(handle, "paused-for-cache", MPV_FORMAT_FLAG, &pausedForCache)
                _ = mpv_get_property(handle, "seeking", MPV_FORMAT_FLAG, &seeking)
                snapshot.buffering = pausedForCache != 0 || seeking != 0
                continuation.resume(returning: snapshot)
            }
        }
    }
}

/// Opt-in libmpv backend (MPVKit): Metal rendering through MoltenVK, VideoToolbox hardware
/// decode, FFmpeg demuxing and libass subtitles. Plays MKV/HEVC/TrueHD/ASS directly where
/// AVFoundation would need a server transcode. Build with `MULTIPLEX_MPV=1`.
@MainActor
@Observable
public final class MPVPlaybackEngine: PlaybackController {
    public let backend = PlaybackBackend.mpv
    public private(set) var state = PlaybackState()
    @ObservationIgnored public var onEnded: (@MainActor () -> Bool)?
    @ObservationIgnored public var onTracksLoaded: (@MainActor () -> Void)?
    @ObservationIgnored public var onStreamLost: (@MainActor (StreamLoss) -> Bool)?
    /// Render target; host it with `MPVSurface`.
    @ObservationIgnored public let layer: CAMetalLayer
    @ObservationIgnored private let core: MPVCore
    @ObservationIgnored private var poll: Task<Void, Never>?
    /// Waits for the server's transcode decision before opening the stream.
    @ObservationIgnored private var opening: Task<Void, Never>?
    @ObservationIgnored private var endReported = false

    /// Returns `nil` when libmpv cannot be created or initialised on this device.
    public init?() {
        guard let created = mpv_create() else { return nil }
        let layer = CAMetalLayer()
        let options: [(String, String)] = [
            ("vo", "gpu-next"),
            ("gpu-api", "vulkan"),
            ("gpu-context", "moltenvk"),
            ("hwdec", "videotoolbox"),
            ("sub-ass", "yes"),
            ("keep-open", "yes"),
            ("idle", "yes"),
        ]
        for (name, value) in options { mpv_set_option_string(created, name, value) }
        var wid = Int64(Int(bitPattern: Unmanaged.passUnretained(layer).toOpaque()))
        mpv_set_option(created, "wid", MPV_FORMAT_INT64, &wid)
        guard mpv_initialize(created) >= 0 else {
            withExtendedLifetime(layer) { mpv_terminate_destroy(created) }
            return nil
        }
        self.layer = layer
        core = MPVCore(handle: created, layer: layer)
    }

    isolated deinit {
        poll?.cancel()
    }

    public func load(_ intent: PlaybackIntent, resumeAtMs: UInt64, autoplay: Bool) {
        guard let source = intent.playableSource(resumeAtMs: resumeAtMs) else {
            state.status = .failed("This item cannot be opened by the mpv player. Try the native player instead.")
            return
        }
        opening?.cancel()
        poll?.cancel()
        state = PlaybackState()
        state.status = .loading
        state.wantsToPlay = autoplay
        endReported = false
        core.setProperty("start", source.startMs > 0 ? String(Double(source.startMs) / 1000) : "none")
        core.setProperty("pause", autoplay ? "no" : "yes")
        guard let decision = intent.transcodeDecisionURL else {
            open(source.url)
            return
        }
        core.command(["stop"])
        opening = Task { [weak self] in
            let failure = await TranscodeDecision.request(decision)
            guard !Task.isCancelled, let self else { return }
            if let failure {
                let place = LivePlaybackSnapshot(positionMs: resumeAtMs, autoplay: autoplay)
                if onStreamLost?(StreamLoss(.neverOpened, at: place, failure: failure)) != true { state.status = .failed(failure) }
            } else {
                open(source.url)
            }
        }
    }

    private func open(_ url: URL) {
        core.command(["loadfile", url.absoluteString, "replace"])
        startPolling()
    }

    public func awaitServer(at place: LivePlaybackSnapshot) {
        settle(.loading)
        core.setProperty("pause", "yes")
        state.isAwaitingServer = true
        state.positionMs = place.positionMs
        state.wantsToPlay = place.autoplay
    }

    public func settle(_ status: PlaybackStatus) {
        opening?.cancel()
        poll?.cancel()
        state.isAwaitingServer = false
        state.status = status
    }

    public func play() {
        state.isHeld = false
        state.wantsToPlay = true
        if state.isAwaitingServer { return }
        core.setProperty("pause", "no")
    }

    public func pause() {
        state.isHeld = false
        state.wantsToPlay = false
        core.setProperty("pause", "yes")
    }

    public func hold(_ held: Bool) {
        if state.isAwaitingServer { return }
        state.isHeld = held
        core.setProperty("pause", held ? "yes" : "no")
    }

    public var reading: PlayerReading {
        PlayerReading(
            positionMs: state.positionMs(at: PlaybackState.clockMs()),
            durationMs: state.durationMs,
            isLoading: !state.isReadyToPlay || state.isSeeking || state.status == .loading,
            isPaused: !state.isUnderWay,
            bufferedMs: []
        )
    }

    public func seek(toMs positionMs: UInt64) {
        if state.isAwaitingServer {
            state.positionMs = positionMs
            return
        }
        core.command(["seek", String(Double(positionMs) / 1000), "absolute+exact"])
        state.positionMs = positionMs
        state.sampledAtMs = PlaybackState.clockMs()
        state.isSeeking = true
    }

    public func setRate(_ rate: Double) {
        core.setProperty("speed", String(rate))
        state.rate = rate
    }

    public func awaitItem() {
        stop()
        state.status = .loading
    }

    public func stop() {
        opening?.cancel()
        opening = nil
        poll?.cancel()
        poll = nil
        core.command(["stop"])
        state = PlaybackState()
    }

    private func startPolling() {
        poll?.cancel()
        let core = core
        poll = Task { [weak self] in
            while !Task.isCancelled {
                let snapshot = await core.snapshot()
                guard !Task.isCancelled else { return }
                self?.apply(snapshot)
                try? await Task.sleep(for: .milliseconds(250))
            }
        }
    }

    private func apply(_ snapshot: MPVCore.Snapshot) {
        if let position = snapshot.positionMs {
            state.positionMs = position
            state.sampledAtMs = snapshot.sampledAtMs
            state.isReadyToPlay = true
        }
        state.isSeeking = snapshot.buffering
        state.durationMs = snapshot.durationMs
        if let rate = snapshot.rate { state.rate = rate }
        state.isHDR = snapshot.isHDR
        if state.isBuffering != snapshot.buffering { state.isBuffering = snapshot.buffering }
        if snapshot.ended {
            state.status = .ended
            if !endReported {
                endReported = true
                if onEnded?() == false { state.status = .loading }
            }
        } else if state.isReadyToPlay {
            state.status = snapshot.paused && !state.isHeld ? .paused : .playing
        }
    }
}

#if canImport(UIKit)
import SwiftUI
import UIKit

/// Hosts an `MPVPlaybackEngine` render layer.
public struct MPVSurface: UIViewRepresentable {
    let engine: MPVPlaybackEngine

    public init(engine: MPVPlaybackEngine) {
        self.engine = engine
    }

    public func makeUIView(context: Context) -> MetalHostView {
        MetalHostView(hosted: engine.layer)
    }

    public func updateUIView(_ view: MetalHostView, context: Context) {}

    public final class MetalHostView: UIView {
        private let hosted: CAMetalLayer

        init(hosted: CAMetalLayer) {
            self.hosted = hosted
            super.init(frame: .zero)
            layer.addSublayer(hosted)
        }

        @available(*, unavailable)
        required init?(coder: NSCoder) { nil }

        override public func layoutSubviews() {
            super.layoutSubviews()
            hosted.frame = bounds
            hosted.contentsScale = traitCollection.displayScale
        }
    }
}
#endif
#endif
