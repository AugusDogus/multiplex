#if (os(iOS) || os(tvOS)) && canImport(Libmpv)
import Foundation
import Libmpv
import MultiplexCore
import Observation
import QuartzCore

/// Opt-in libmpv backend (MPVKit): Metal rendering through MoltenVK, VideoToolbox hardware
/// decode, FFmpeg demuxing and libass subtitles. Plays MKV/HEVC/TrueHD/ASS directly where
/// AVFoundation would need a server transcode. Build with `MULTIPLEX_MPV=1`.
@MainActor
@Observable
public final class MPVPlaybackEngine: PlaybackController {
    public let backend = PlaybackBackend.mpv
    public private(set) var state = PlaybackState()
    @ObservationIgnored public var onEnded: (@MainActor () -> Void)?
    /// Render target; host it with `MPVSurface`.
    @ObservationIgnored public let layer = CAMetalLayer()
    @ObservationIgnored private var handle: OpaquePointer?
    @ObservationIgnored private var poll: Task<Void, Never>?
    @ObservationIgnored private var endReported = false

    /// Returns `nil` when libmpv cannot be created or initialised on this device.
    public init?() {
        guard let created = mpv_create() else { return nil }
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
            mpv_terminate_destroy(created)
            return nil
        }
        handle = created
    }

    isolated deinit {
        poll?.cancel()
        if let handle { mpv_terminate_destroy(handle) }
    }

    public func load(_ intent: PlaybackIntent, resumeAtMs: UInt64, autoplay: Bool) {
        guard handle != nil, let source = intent.playableSource(resumeAtMs: resumeAtMs) else {
            state.status = .failed("This item cannot be opened by the mpv player. Try the native player instead.")
            return
        }
        state = PlaybackState()
        state.status = .loading
        endReported = false
        setProperty("start", source.startMs > 0 ? String(Double(source.startMs) / 1000) : "none")
        setProperty("pause", autoplay ? "no" : "yes")
        command(["loadfile", source.url.absoluteString, "replace"])
        startPolling()
    }

    public func play() { setProperty("pause", "no") }
    public func pause() { setProperty("pause", "yes") }

    public func seek(toMs positionMs: UInt64) {
        command(["seek", String(Double(positionMs) / 1000), "absolute+exact"])
        state.positionMs = positionMs
    }

    public func setRate(_ rate: Double) {
        setProperty("speed", String(rate))
        state.rate = rate
    }

    public func stop() {
        poll?.cancel()
        poll = nil
        command(["stop"])
        state = PlaybackState()
    }

    private func startPolling() {
        poll?.cancel()
        poll = Task { [weak self] in
            while !Task.isCancelled {
                self?.refresh()
                try? await Task.sleep(for: .milliseconds(250))
            }
        }
    }

    private func refresh() {
        guard let handle else { return }
        var position = 0.0
        var duration = 0.0
        var speed = 1.0
        var paused: Int32 = 0
        var eof: Int32 = 0
        if mpv_get_property(handle, "time-pos", MPV_FORMAT_DOUBLE, &position) >= 0, position.isFinite, position >= 0 {
            state.positionMs = UInt64(position * 1000)
        }
        let hasDuration = mpv_get_property(handle, "duration", MPV_FORMAT_DOUBLE, &duration) >= 0
        state.durationMs = hasDuration && duration.isFinite && duration > 0 ? UInt64(duration * 1000) : nil
        if mpv_get_property(handle, "speed", MPV_FORMAT_DOUBLE, &speed) >= 0 { state.rate = speed }
        if let gamma = mpv_get_property_string(handle, "video-params/gamma") {
            let value = String(cString: gamma)
            mpv_free(gamma)
            state.isHDR = value == "pq" || value == "hlg"
        }
        _ = mpv_get_property(handle, "eof-reached", MPV_FORMAT_FLAG, &eof)
        _ = mpv_get_property(handle, "pause", MPV_FORMAT_FLAG, &paused)
        if eof != 0 {
            state.status = .ended
            if !endReported {
                endReported = true
                onEnded?()
            }
        } else {
            state.status = paused != 0 ? .paused : .playing
        }
    }

    private func setProperty(_ name: String, _ value: String) {
        guard let handle else { return }
        mpv_set_property_string(handle, name, value)
    }

    private func command(_ args: [String]) {
        guard let handle else { return }
        var cArgs: [UnsafePointer<CChar>?] = args.map { UnsafePointer(strdup($0)) }
        cArgs.append(nil)
        defer { for pointer in cArgs { free(UnsafeMutablePointer(mutating: pointer)) } }
        mpv_command(handle, &cArgs)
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
