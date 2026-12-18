#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import MultiplexFeatures
import SwiftUI
import UIKit

/// iPhone and iPad shell: native Liquid Glass tab bar that becomes a sidebar on iPad,
/// minimises on scroll, and carries the music mini-player above it.
@main
struct MultiplexApp: App {
    @State private var model = AppModel(
        tier: .tier1,
        platform: "iOS",
        device: UIDevice.current.userInterfaceIdiom == .pad ? "iPad" : "iPhone"
    )

    var body: some Scene {
        WindowGroup {
            MultiplexRootView { MobileShell() }
                .environment(model)
                .multiplexThemeRoot(tier: .tier1)
        }
    }
}

private enum Destination: Hashable {
    case media(MediaKind)
    case together
}

private struct MobileShell: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @State private var selection = Destination.media(.movies)

    var body: some View {
        @Bindable var player = app.player
        TabView(selection: $selection) {
            ForEach(MediaKind.allCases, id: \.self) { kind in
                Tab(kind.label, systemImage: kind.systemImage, value: Destination.media(kind)) {
                    screen(for: kind).musicAccessory()
                }
            }
            Tab("Watch Together", systemImage: "person.2.fill", value: Destination.together) {
                WatchTogetherView().musicAccessory()
            }
        }
        .tabViewStyle(.sidebarAdaptable)
        .tabBarMinimizeBehavior(.onScrollDown)
        .fullScreenCover(isPresented: $player.isFullScreen, onDismiss: dismissedPlayer) {
            PlayerScreen()
                .environment(app)
                .environment(\.multiplexTheme, theme)
        }
    }

    @ViewBuilder
    private func screen(for kind: MediaKind) -> some View {
        switch kind {
        case .movies, .tv, .music: BrowseView(kind: kind)
        case .liveTV: LiveTVView()
        case .photos: PhotosView()
        }
    }

    private func dismissedPlayer() {
        if case .video = app.player.presentation { app.player.stop() }
    }
}

private extension View {
    /// Music keeps playing across tabs; the mini-player floats on glass above the tab bar.
    func musicAccessory() -> some View {
        modifier(MusicAccessory())
    }
}

private struct MusicAccessory: ViewModifier {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    func body(content: Content) -> some View {
        content.safeAreaInset(edge: .bottom) {
            if case .music = app.player.presentation {
                MiniPlayer()
                    .multiplexGlass(in: Capsule(), interactive: true)
                    .padding(.horizontal, theme.edgeInset)
            }
        }
    }
}
#endif
