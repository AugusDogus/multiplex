import MultiplexDesign
import MultiplexDesignTokens
import MultiplexFeatures
import SwiftUI
import UIKit

/// Xcode iOS 26 app target entry point (`MultiplexiOS`, bundle ID `gg.multiplex.ios`).
@main
struct MultiplexiOSApp: App {
    @UIApplicationDelegateAdaptor(MultiplexAppDelegate.self) private var appDelegate
    @State private var model = AppModel(
        tier: .tier1,
        platform: "iOS",
        device: UIDevice.current.userInterfaceIdiom == .pad ? "iPad" : "iPhone"
    )

    var body: some Scene {
        WindowGroup {
            MultiplexRootView { MultiplexMobileShell() }
                .environment(model)
                .multiplexThemeRoot(tier: .tier1)
                .onOpenURL { url in
                    model.handleDeepLink(url)
                }
        }
    }
}
