#if os(iOS)
import UIKit

/// Lets the player hold an iPhone in landscape. SwiftUI has no way to ask for an orientation, so
/// both app entry points install this delegate.
public final class MultiplexAppDelegate: NSObject, UIApplicationDelegate {
    public func application(
        _ application: UIApplication,
        supportedInterfaceOrientationsFor window: UIWindow?
    ) -> UIInterfaceOrientationMask {
        PlayerOrientation.supported
    }
}

@MainActor
enum PlayerOrientation {
    private static var isInPlayer = false

    static var supported: UIInterfaceOrientationMask {
        guard UIDevice.current.userInterfaceIdiom == .phone else { return .all }
        return isInPlayer ? .landscape : .allButUpsideDown
    }

    /// Turns an iPhone to landscape for the player, and back upright after it. iPads stay put.
    static func setInPlayer(_ inPlayer: Bool) {
        guard UIDevice.current.userInterfaceIdiom == .phone, inPlayer != isInPlayer else { return }
        isInPlayer = inPlayer
        for case let scene as UIWindowScene in UIApplication.shared.connectedScenes {
            for window in scene.windows {
                var controller = window.rootViewController
                while let current = controller {
                    current.setNeedsUpdateOfSupportedInterfaceOrientations()
                    controller = current.presentedViewController
                }
            }
            scene.requestGeometryUpdate(.iOS(interfaceOrientations: inPlayer ? .landscapeRight : .portrait))
        }
    }
}
#endif
