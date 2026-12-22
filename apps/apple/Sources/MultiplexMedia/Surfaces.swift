#if os(iOS) || os(tvOS)
import AVFoundation
import AVKit
import MediaPlayer
import MultiplexCore
import SwiftUI
import UIKit

/// Video surface for whichever engine is playing.
public struct PlayerSurface: View {
    let controller: any PlaybackController

    public init(controller: any PlaybackController) {
        self.controller = controller
    }

    public var body: some View {
        switch controller {
        case let engine as AVPlayerPlaybackEngine:
            AVPlayerSurface(engine: engine)
        #if canImport(Libmpv)
        case let engine as MPVPlaybackEngine:
            MPVSurface(engine: engine)
        #endif
        default:
            Color.clear
        }
    }
}

/// `AVPlayerLayer` host without the system controls, so Multiplex chrome sits on top.
/// On iOS, binds `AVPictureInPictureController` to the hosted `AVPlayerLayer`.
public struct AVPlayerSurface: UIViewRepresentable {
    let player: AVPlayer
    let engine: AVPlayerPlaybackEngine?

    public init(player: AVPlayer) {
        self.player = player
        self.engine = nil
    }

    public init(engine: AVPlayerPlaybackEngine) {
        self.player = engine.player
        self.engine = engine
    }

    public func makeUIView(context: Context) -> PlayerLayerView {
        let view = PlayerLayerView(player: player)
        #if os(iOS)
        if let engine {
            let layer = view.playerLayer
            Task { @MainActor in
                engine.attachPictureInPicture(to: layer)
            }
        }
        #endif
        return view
    }

    public func updateUIView(_ view: PlayerLayerView, context: Context) {
        if view.playerLayer.player !== player {
            view.playerLayer.player = player
        }
    }

    public final class PlayerLayerView: UIView {
        override public class var layerClass: AnyClass { AVPlayerLayer.self }

        var playerLayer: AVPlayerLayer {
            guard let layer = self.layer as? AVPlayerLayer else {
                preconditionFailure("PlayerLayerView backing layer must be AVPlayerLayer")
            }
            return layer
        }

        init(player: AVPlayer) {
            super.init(frame: .zero)
            playerLayer.player = player
            playerLayer.videoGravity = .resizeAspect
        }

        @available(*, unavailable)
        required init?(coder: NSCoder) { nil }
    }
}

/// System AirPlay route picker, drawn clear so the host's own icon shows through. The system
/// still draws its highlighted icon while a route is active.
public struct AirPlayButton: UIViewRepresentable {
    public init() {}

    public func makeUIView(context: Context) -> AVRoutePickerView {
        let picker = AVRoutePickerView()
        picker.prioritizesVideoDevices = true
        picker.tintColor = .clear
        return picker
    }

    public func updateUIView(_ view: AVRoutePickerView, context: Context) {}
}

/// Lock screen / Control Center / Siri Remote integration for background music.
@MainActor
public final class NowPlayingBridge {
    private var targets: [(MPRemoteCommand, Any)] = []

    public init() {}

    public func attach(to controller: any PlaybackController, onNext: @escaping @MainActor () -> Void, onPrevious: @escaping @MainActor () -> Void) {
        detach()
        let center = MPRemoteCommandCenter.shared()
        func bind(_ command: MPRemoteCommand, _ action: @escaping @MainActor () -> Void) {
            let token = command.addTarget { _ in
                MainActor.assumeIsolated { action() }
                return .success
            }
            targets.append((command, token))
        }
        bind(center.playCommand) { [weak controller] in controller?.play() }
        bind(center.pauseCommand) { [weak controller] in controller?.pause() }
        bind(center.togglePlayPauseCommand) { [weak controller] in
            guard let controller else { return }
            if controller.state.status == .playing { controller.pause() } else { controller.play() }
        }
        bind(center.nextTrackCommand, onNext)
        bind(center.previousTrackCommand, onPrevious)
    }

    public func update(title: String, artist: String?, state: PlaybackState) {
        var info: [String: Any] = [
            MPMediaItemPropertyTitle: title,
            MPNowPlayingInfoPropertyElapsedPlaybackTime: Double(state.positionMs) / 1000,
            MPNowPlayingInfoPropertyPlaybackRate: state.status == .playing ? state.rate : 0,
        ]
        if let artist { info[MPMediaItemPropertyArtist] = artist }
        if let duration = state.durationMs { info[MPMediaItemPropertyPlaybackDuration] = Double(duration) / 1000 }
        MPNowPlayingInfoCenter.default().nowPlayingInfo = info
    }

    public func detach() {
        for (command, token) in targets { command.removeTarget(token) }
        targets.removeAll()
        MPNowPlayingInfoCenter.default().nowPlayingInfo = nil
    }
}
#endif
