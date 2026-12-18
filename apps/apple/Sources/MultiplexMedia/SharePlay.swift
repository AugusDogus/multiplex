#if (os(iOS) || os(tvOS)) && canImport(GroupActivities)
import AVFoundation
import Foundation
import GroupActivities

/// FaceTime SharePlay fallback for Watch Together. Plex SyncPlay stays the source of truth
/// across every Multiplex platform; SharePlay only coordinates nearby Apple devices that
/// are already in a FaceTime call, through `AVPlaybackCoordinator`.
public struct WatchTogetherActivity: GroupActivity {
    public static let activityIdentifier = "gg.multiplex.watch-together"

    public let roomID: String
    public let title: String

    public init(roomID: String, title: String) {
        self.roomID = roomID
        self.title = title
    }

    public var metadata: GroupActivityMetadata {
        var metadata = GroupActivityMetadata()
        metadata.title = title
        metadata.type = .watchTogether
        return metadata
    }
}

@MainActor
public final class SharePlayCoordinator {
    private var sessions: Task<Void, Never>?

    public init() {}

    /// Joins incoming SharePlay sessions and hands playback coordination to AVPlayer.
    public func start(coordinating engine: AVPlayerPlaybackEngine) {
        sessions?.cancel()
        sessions = Task { [weak engine] in
            for await session in WatchTogetherActivity.sessions() {
                guard let engine else { return }
                engine.player.playbackCoordinator.coordinateWithSession(session)
                session.join()
            }
        }
    }

    /// Offers the room to the current FaceTime call. Returns whether the system accepted it.
    public func offer(roomID: String, title: String) async -> Bool {
        let activity = WatchTogetherActivity(roomID: roomID, title: title)
        switch await activity.prepareForActivation() {
        case .activationPreferred:
            return (try? await activity.activate()) ?? false
        case .activationDisabled, .cancelled:
            return false
        @unknown default:
            return false
        }
    }

    public func stop() {
        sessions?.cancel()
        sessions = nil
    }
}
#endif
