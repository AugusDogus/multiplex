#if os(iOS) || os(tvOS)
import AVFoundation
import Foundation
import MultiplexCore

/// One selectable audio or subtitle track reported by the active playback engine.
public struct MediaTrackOption: Sendable, Hashable, Identifiable {
    public let id: String
    public let index: Int
    public let displayName: String
    public let rawDisplayName: String
    public let languageCode: String?
    public let isSelected: Bool
    public let isForced: Bool
    public let isSDH: Bool

    public init(
        id: String,
        index: Int = 0,
        displayName: String,
        rawDisplayName: String? = nil,
        languageCode: String? = nil,
        isSelected: Bool = false,
        isForced: Bool = false,
        isSDH: Bool = false
    ) {
        self.id = id
        self.index = index
        self.displayName = displayName
        self.rawDisplayName = rawDisplayName ?? displayName
        self.languageCode = languageCode
        self.isSelected = isSelected
        self.isForced = isForced
        self.isSDH = isSDH
    }

    public var descriptor: MediaTrackDescriptor {
        MediaTrackDescriptor(
            id: id,
            index: index,
            displayName: displayName,
            rawDisplayName: rawDisplayName,
            languageCode: languageCode,
            isForced: isForced,
            isSDH: isSDH
        )
    }
}

/// Observable player state shared by every backend.
public struct PlaybackState: Sendable, Equatable {
    public typealias Status = PlaybackStatus

    public var status: Status = .idle
    /// Play was asked for last, not pause. While loading, only this says which.
    public var wantsToPlay = false
    public var positionMs: UInt64 = 0
    /// `nil` while unknown or for live streams.
    public var durationMs: UInt64?
    /// How far a live stream plays behind the newest part the server has.
    public var behindLiveMs: UInt64 = 0
    /// Where a live stream can be skipped to.
    public var liveReach = LiveReach()
    public var rate: Double = 1
    /// True when the current video is HDR, so chrome withdraws Liquid Glass over it.
    public var isHDR = false
    /// The loaded item can accept seeks and play/pause (AVPlayerItem `.readyToPlay`).
    public var isReadyToPlay = false
    /// The player is stalled waiting for media data: AVPlayer waiting to play or not likely to
    /// keep up, or mpv paused for cache or seeking.
    public var isBuffering = false
    /// Waiting for a server that has sent nothing for a while. The player keeps trying.
    public var isStarved = false
    /// The stream is lost, and its server is asked until it is back. The last picture stays.
    public var isAwaitingServer = false
    /// On its way to another place. `positionMs` is that place already.
    public var isSeeking = false
    /// The picture stands still although the player plays: see `PlaybackController.hold`.
    public var isHeld = false
    /// `PlaybackState.clockMs()` when `positionMs` was sampled from the player.
    public var sampledAtMs: UInt64 = 0
    /// Audio tracks exposed by the active media asset (`AVMediaSelectionGroup` or mpv).
    public var audioTracks: [MediaTrackOption] = []
    /// Subtitle / closed-caption tracks exposed by the active media asset.
    public var subtitleTracks: [MediaTrackOption] = []
    /// Whether Picture-in-Picture can start for the current video surface.
    public var isPictureInPicturePossible = false
    /// Whether Picture-in-Picture is currently active.
    public var isPictureInPictureActive = false
    /// Live video frame aspect ratio (`width / height`) reported by the active player item.
    public var videoAspectRatio: Double?

    public init() {}

    /// Whether the play button pauses.
    public var isUnderWay: Bool { status.isUnderWay(wantsToPlay: wantsToPlay) }

    /// Buffered enough to play smoothly; drives the automatic SyncPlay `Set.ready` signal.
    public var isPlayerReady: Bool {
        ReadyReporter.isPlayerReady(isReadyToPlay: isReadyToPlay, isBuffering: isBuffering)
    }

    /// Monotonic milliseconds for `sampledAtMs`.
    public static func clockMs() -> UInt64 {
        DispatchTime.now().uptimeNanoseconds / 1_000_000
    }

    /// How far behind the broadcast a live stream is at `nowMs`. The player samples nothing while it is
    /// paused, and the broadcast goes on without it.
    public func behindLiveMs(at nowMs: UInt64) -> UInt64 {
        guard status == .paused, sampledAtMs > 0, nowMs > sampledAtMs else { return behindLiveMs }
        return behindLiveMs + (nowMs - sampledAtMs)
    }

    /// Where skipping `stepMs` through a live stream lands; `nil` when there is nowhere to go that way.
    public func liveSkipTarget(back: Bool, stepMs: UInt64, at nowMs: UInt64) -> UInt64? {
        liveReach.skipped(from: positionMs, behindMs: behindLiveMs(at: nowMs), back: back, stepMs: stepMs)
    }

    /// `positionMs` projected to `nowMs` while playing, so a 250ms sample never reads as drift.
    public func positionMs(at nowMs: UInt64) -> UInt64 {
        guard status == .playing, !isHeld, !isSeeking, sampledAtMs > 0, nowMs > sampledAtMs else { return positionMs }
        return positionMs + UInt64(Double(nowMs - sampledAtMs) * max(0, rate))
    }
}

/// Playback engines Multiplex can drive. libmpv is opt-in (`MULTIPLEX_MPV=1`).
public enum PlaybackBackend: String, Sendable, CaseIterable {
    case avFoundation
    case mpv

    public var decoder: DecoderProfile {
        switch self {
        case .avFoundation: .avFoundation(playsHDR: AVPlayer.eligibleForHDRPlayback)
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
    /// Called once when the current item plays to its end (music queue advance, rotation). Returns whether
    /// that was the end, and not a stream that broke off.
    var onEnded: (@MainActor () -> Bool)? { get set }
    /// Called when the loaded asset finishes discovering its native audio and subtitle tracks.
    var onTracksLoaded: (@MainActor () -> Void)? { get set }
    /// Called when the open stream is lost. Returns whether something is done about it; else it failed.
    var onStreamLost: (@MainActor (StreamLoss) -> Bool)? { get set }

    /// Stands still at `place` with its last picture until another `load`. Playing, pausing and seeking
    /// only change what that has to do.
    func awaitServer(at place: LivePlaybackSnapshot)
    /// Leaves a lost stream at `status`, because it is not opened again.
    func settle(_ status: PlaybackStatus)
    /// Leaves what played and shows that the next item is on its way.
    func awaitItem()
    func load(_ intent: PlaybackIntent, resumeAtMs: UInt64, autoplay: Bool)
    func play()
    func pause()
    func seek(toMs positionMs: UInt64)
    /// SyncPlay soft-nudge or user playback speed.
    func setRate(_ rate: Double)
    /// Stands the picture still and goes on again. It is no pause: `state` stays playing meanwhile.
    func hold(_ held: Bool)
    /// What a Watch Together room has to know of the player, as of this moment.
    var reading: PlayerReading { get }
    func selectAudioTrack(id: String)
    /// Pass `nil` to disable subtitles.
    func selectSubtitleTrack(id: String?)
    func togglePictureInPicture()
    func stop()
}

public extension PlaybackController {
    func selectAudioTrack(id: String) {}
    func selectSubtitleTrack(id: String?) {}
    func togglePictureInPicture() {}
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

/// Asks PMS how it will transcode a stream, which it requires before serving one.
enum TranscodeDecision {
    /// Returns what went wrong, or nil once the stream can open. A server without the endpoint (404)
    /// needs no decision.
    static func request(_ url: URL, transport: any HTTPTransport = URLSessionHTTPTransport()) async -> Problem? {
        let request = HTTPRequest(method: .get, url: url, headers: ["Accept": "application/json"], body: nil, timeout: .seconds(15))
        do throws(PlexError) {
            let status = try await transport.send(request, operation: "Prepare the stream").status
            if (200..<300).contains(status) || status == 404 { return nil }
            return Problem("Your Plex server could not prepare this stream. Try again, or pick a lower quality.", details: "HTTP \(status)")
        } catch {
            return Problem(error)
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
