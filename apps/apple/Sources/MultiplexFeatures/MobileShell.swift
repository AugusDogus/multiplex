#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Shared iPhone and iPad shell: native iOS 26 Liquid Glass floating 3-tab pill (Home, Library,
/// Rooms) + 1 detached `.tabRole(.search)` Search tab. Every library (Movies, TV Shows, Music,
/// Live TV, Photos, Downloads) lives behind the Library tab's section switcher.
public struct MultiplexMobileShell: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @State private var selection = AppTab.home

    public init() {}

    public var body: some View {
        @Bindable var player = app.player
        TabView(selection: $selection) {
            Tab("Home", systemImage: "house.fill", value: AppTab.home) {
                HomeView().musicAccessory()
            }
            Tab("Library", systemImage: "square.grid.2x2.fill", value: AppTab.library) {
                LibraryView().musicAccessory()
            }
            Tab("Rooms", systemImage: "person.2.fill", value: AppTab.rooms) {
                WatchTogetherView().musicAccessory()
            }
            Tab("Search", systemImage: "magnifyingglass", value: AppTab.search, role: .search) {
                SearchView().musicAccessory()
            }
        }
        .tabViewStyle(.sidebarAdaptable)
        .tabBarMinimizeBehavior(.onScrollDown)
        .onChange(of: app.requestedTab) { _, next in
            if let next {
                selection = next
                app.requestedTab = nil
            }
        }
        .fullScreenCover(isPresented: $player.isFullScreen, onDismiss: dismissedPlayer) {
            PlayerScreen()
                .environment(app)
                .environment(\.multiplexTheme, theme)
        }
    }

    private func dismissedPlayer() {
        if case .video = app.player.presentation { app.closePlayer() }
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
        content.safeAreaInset(edge: .bottom, spacing: 0) {
            if case .music = app.player.presentation {
                MiniPlayer()
                    .multiplexGlass(in: Capsule(), interactive: true)
                    .padding(.horizontal, theme.edgeInset)
                    .padding(.bottom, theme.gap / 2)
            }
        }
    }
}
#endif
