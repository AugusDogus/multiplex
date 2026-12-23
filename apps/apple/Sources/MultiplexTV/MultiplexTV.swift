#if os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import MultiplexFeatures
import SwiftUI

/// The Apple TV app. Its design is `spec/design/tv.md`.
@main
struct MultiplexTV: App {
    @State private var model = AppModel(tier: .tier2, platform: "tvOS", device: "Apple TV")

    var body: some Scene {
        WindowGroup {
            MultiplexRootView { TVShell() }
                .environment(model)
                .multiplexThemeRoot(tier: .tier2)
                .onOpenURL { url in
                    model.handleDeepLink(url)
                }
        }
    }
}
#endif
