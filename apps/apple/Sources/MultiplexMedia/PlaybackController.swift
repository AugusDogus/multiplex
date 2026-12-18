#if os(iOS) || os(tvOS)
import Foundation
import MultiplexCore

/// Observable player state shared by every backend.
public struct PlaybackState: Sendable, Equatable {
    public enum Status: Sendable, Equatable {
        case idle
        case loading
        case playing
        case paused
        case ended
        case failed(String)
    }

    public var status: Status = .idle
    public var positionMs: UInt64 = 0
    /// `nil` while unknown or for live streams.
    public var durationMs: UInt64?
    public var rate: Double = 1
    /// True when the current video is HDR, so chrome withdraws Liquid Glass over it.
    public var isHDR = false
    /// The loaded item can accept seeks and play/pause (AVPlayerItem `.readyToPlay`).
    public var isReadyToPlay = false
    /// `PlaybackState.clockMs()` when `positionMs` was sampled from the player.
    public var sampledAtMs: UInt64 = 0

    public init() {}

    /// Monotonic milliseconds for `sampledAtMs`.
    public static func clockMs() -> UInt64 {
        DispatchTime.now().uptimeNanoseconds / 1_000_000
    }

    /// `positionMs` projected to `nowMs` while playing, so a 250ms sample never reads as drift.
    public func positionMs(at nowMs: UInt64) -> UInt64 {
        guard status == .playing, sampledAtMs > 0, nowMs > sampledAtMs else { return positionMs }
        return positionMs + UInt64(Double(nowMs - sampledAtMs) * max(0, rate))
    }
}

/// Playback engines Multiplex can drive. libmpv is opt-in (`MULTIPLEX_MPV=1`).
public enum PlaybackBackend: String, Sendable, CaseIterable {
    case avFoundation
    case mpv

    public var decoder: DecoderProfile {
        switch self {
        case .avFoundation: .avFoundation
        case .mpv: .mpv
        }
    }

    /// Backends compiled into this build, preferred first.
    public static var available: [PlaybackBackend] {
        #if canImport(Libmpv)
        [.mpv, .avFoundation]
        #else
        [.avFoundation]
        #endif
    }
}

/// One playback engine. All calls happen on the main actor; engines are `@Observable`.
@MainActor
public protocol PlaybackController: AnyObject, Sendable {
    var backend: PlaybackBackend { get }
    var state: PlaybackState { get }
    /// Called once when the current item plays to its end (music queue advance, rotation).
    var onEnded: (@MainActor () -> Void)? { get set }

    func load(_ intent: PlaybackIntent, resumeAtMs: UInt64, autoplay: Bool)
    func play()
    func pause()
    func seek(toMs positionMs: UInt64)
    /// SyncPlay soft-nudge: temporary rate within `DriftConfig` bounds.
    func setRate(_ rate: Double)
    func stop()
}

extension PlaybackIntent {
    /// Where to start, and the URL to open, for audio/video intents. Images are not playable.
    func playableSource(resumeAtMs: UInt64) -> (url: URL, startMs: UInt64, isLive: Bool)? {
        switch self {
        case let .direct(url, _, _):
            (url, resumeAtMs, false)
        case let .hls(url, _, live, startSeconds):
            (url, live ? 0 : UInt64(max(0, startSeconds) * 1000), live)
        case .image:
            nil
        }
    }
}

@MainActor
public enum PlaybackEngines {
    public static func make(_ backend: PlaybackBackend) -> any PlaybackController {
        switch backend {
        case .avFoundation:
            return AVPlayerPlaybackEngine()
        case .mpv:
            #if canImport(Libmpv)
            if let engine = MPVPlaybackEngine() { return engine }
            #endif
            return AVPlayerPlaybackEngine()
        }
    }
}
#endif
