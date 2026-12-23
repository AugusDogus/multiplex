#if os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import MultiplexFeatures
import SwiftUI

/// Apple TV shell: native tvOS 26 top tab bar (it slides away as content scrolls), system
/// focus lift and parallax on every tile, 10-foot hero and Watch Together room. Tier 2
/// tokens: dark only, 5% overscan-safe insets, larger posters and type floors.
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

private enum Destination: Hashable {
    case home
    case media(MediaKind)
    case search
    case you
}

private struct TVShell: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @State private var selection = Destination.home

    var body: some View {
        @Bindable var player = app.player
        TabView(selection: $selection) {
            Tab("Home", systemImage: "house.fill", value: Destination.home) {
                TVHomeView()
            }
            ForEach(MediaKind.allCases, id: \.self) { kind in
                Tab(kind.label, systemImage: kind.systemImage, value: Destination.media(kind)) {
                    screen(for: kind)
                }
            }
            Tab("Search", systemImage: "magnifyingglass", value: Destination.search, role: .search) {
                TVSearchView()
            }
            Tab("You", systemImage: "person.crop.circle.fill", value: Destination.you) {
                TVAccountView()
            }
        }
        .onChange(of: app.requestedTab) { _, next in
            guard let next else { return }
            switch next {
            case .home: selection = .home
            case .you: selection = .you
            case .library: selection = .media(.movies)
            case .search: selection = .search
            }
            app.requestedTab = nil
        }
        .overlay(alignment: .bottomTrailing) {
            if case .music = app.player.presentation {
                MiniPlayer()
                    .frame(maxWidth: theme.posterWidth * 3)
                    .multiplexGlass(in: Capsule())
                    .padding(theme.edgeInset)
            }
        }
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
        if case .video = app.player.presentation { app.closePlayer() }
    }
}
#endif
