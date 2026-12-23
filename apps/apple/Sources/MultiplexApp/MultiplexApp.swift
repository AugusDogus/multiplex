#if os(iOS)
import MultiplexDesign
import MultiplexDesignTokens
import MultiplexFeatures
import SwiftUI
import UIKit

/// iPhone and iPad entry point for SwiftPM / xtool builds.
@main
struct MultiplexApp: App {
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
#endif
