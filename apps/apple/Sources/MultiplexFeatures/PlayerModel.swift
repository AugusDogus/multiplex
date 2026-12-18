#if os(iOS) || os(tvOS)
import Foundation
import MultiplexCore
import MultiplexDesignTokens
import MultiplexMedia
import Observation

/// What is on screen in the player, and the music queue behind the mini-player.
@MainActor
@Observable
public final class PlayerModel {
    public enum Presentation: Equatable {
        case none
        /// Full-screen video (movies, episodes, Live TV).
        case video(MediaItem)
        /// Music keeps playing in the background behind the mini-player.
        case music(MediaItem)
    }

    public private(set) var presentation: Presentation = .none
    public private(set) var queue: MusicQueue?
    public private(set) var error: PlexError?
    public var isFullScreen = false
    public private(set) var controller: any PlaybackController
    @ObservationIgnored var server: VerifiedServer?
    @ObservationIgnored private let identity: ClientIdentity
    @ObservationIgnored private let tier: MultiplexTier
    @ObservationIgnored private let nowPlaying = NowPlayingBridge()

    init(identity: ClientIdentity, tier: MultiplexTier, backend: PlaybackBackend = PlaybackBackend.available.first ?? .avFoundation) {
        self.identity = identity
        self.tier = tier
        controller = PlaybackEngines.make(backend)
        controller.onEnded = { [weak self] in self?.itemEnded() }
    }

    public var current: MediaItem? {
        switch presentation {
        case .none: nil
        case let .video(item), let .music(item): item
        }
    }

    /// Loads a Watch Together room's item paused at the start of its timeline. The room, not
    /// personal resume state or autoplay, decides where playback is; `RoomModel` applies it.
    func prepareForRoom(_ item: MediaItem) {
        queue = nil
        start(item, presentation: .video(item), resumeAtMs: 0, autoplay: false)
        isFullScreen = true
    }

    /// Plans and starts `item`. Tracks start a queue (`queue` defaults to just this track).
    public func play(_ item: MediaItem, queue tracks: [MediaItem] = []) {
        if item.playable == .audio {
            let all = tracks.isEmpty ? [item] : tracks
            queue = MusicQueue(tracks: all, startAt: all.firstIndex { $0.ratingKey == item.ratingKey } ?? 0)
            start(item, presentation: .music(item))
            nowPlaying.attach(to: controller, onNext: { [weak self] in self?.next() }, onPrevious: { [weak self] in self?.previous() })
        } else {
            queue = nil
            start(item, presentation: .video(item))
            isFullScreen = true
        }
    }

    private func start(_ item: MediaItem, presentation: Presentation) {
        start(item, presentation: presentation, resumeAtMs: UInt64(max(0, item.viewOffset ?? 0)), autoplay: true)
    }

    private func start(_ item: MediaItem, presentation: Presentation, resumeAtMs: UInt64, autoplay: Bool) {
        guard let server else { return }
        do throws(PlexError) {
            let intent = try PlaybackPlanner.plan(
                identity: identity,
                server: server,
                item: item,
                decoder: controller.backend.decoder,
                offsetSeconds: Double(resumeAtMs) / 1000,
                viewport: (
                    width: MultiplexTokens.capabilities(for: tier).logicalWidth,
                    height: MultiplexTokens.capabilities(for: tier).logicalHeight
                )
            )
            error = nil
            self.presentation = presentation
            controller.load(intent, resumeAtMs: resumeAtMs, autoplay: autoplay)
        } catch {
            self.error = error
        }
    }

    func clearError() { error = nil }

    public func next() {
        guard var queue, queue.advance() else { return stop() }
        self.queue = queue
        start(queue.current, presentation: .music(queue.current))
    }

    public func previous() {
        guard var queue else { return }
        queue.previous()
        self.queue = queue
        start(queue.current, presentation: .music(queue.current))
    }

    public func cycleRepeat() {
        guard var queue else { return }
        queue.repeatMode = switch queue.repeatMode {
        case .off: .all
        case .all: .one
        case .one: .off
        }
        self.queue = queue
    }

    public func stop() {
        controller.stop()
        nowPlaying.detach()
        presentation = .none
        queue = nil
        isFullScreen = false
    }

    /// Refreshes lock-screen metadata; called from the mini-player's timeline.
    public func publishNowPlaying() {
        guard case let .music(track) = presentation else { return }
        nowPlaying.update(title: track.title, artist: track.grandparentTitle, state: controller.state)
    }

    private func itemEnded() {
        if case .music = presentation { next() }
    }
}
#endif
