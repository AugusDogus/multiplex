#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI
import UIKit

/// iPhone and iPad shell: the Liquid Glass tab bar with Home, Library and You, plus a detached
/// Search tab. You opens the account drawer over the current page and is never selected.
public struct MultiplexMobileShell: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @State private var profileIcon: UIImage?

    public init() {}

    public var body: some View {
        @Bindable var player = app.player
        @Bindable var router = app.router
        TabView(selection: Binding(get: { router.tab }, set: { router.select($0) })) {
            Tab("Home", systemImage: "house.fill", value: AppTab.home) {
                PageStack(path: $router.home) { HomeView() }
            }
            Tab("Library", systemImage: "square.grid.2x2.fill", value: AppTab.library) {
                PageStack(path: $router.library, hasOwnHeader: true) { LibraryView() }
            }
            Tab(value: AppTab.you) {
                Color.clear
            } label: {
                Label {
                    Text("You")
                } icon: {
                    if let profileIcon = profileIcon ?? ProfilePhoto.tabIconNow(app.profilePhoto(app.session?.user.thumb)) {
                        Image(uiImage: profileIcon)
                    } else {
                        Image(systemName: "person.crop.circle.fill")
                    }
                }
            }
            Tab("Search", systemImage: "magnifyingglass", value: AppTab.search, role: .search) {
                PageStack(path: $router.search) { SearchView() }
            }
        }
        .tabViewStyle(.sidebarAdaptable)
        .tabBarMinimizeBehavior(.onScrollDown)
        // One press is enough to type.
        .tabViewSearchActivation(.searchTabSelection)
        .opensInsteadOfTab(at: 2) { router.select(.you) }
        .keepsStatusBarRoom()
        .task(id: app.session?.user.thumb) {
            profileIcon = await ProfilePhoto.tabIcon(app.profilePhoto(app.session?.user.thumb))
        }
        .onChange(of: app.requestedTab, initial: true) { _, next in
            guard let next else { return }
            router.select(next)
            app.requestedTab = nil
        }
        .sheet(item: $router.sheet) { sheet in
            AppSheetView(sheet: sheet)
                .environment(app)
                .environment(\.multiplexTheme, theme)
        }
        .fullScreenCover(item: $router.lightbox) { photo in
            PhotoLightboxView(photo: photo) { router.lightbox = nil }
                .keepsStatusBarRoom()
                .environment(app)
                .environment(\.multiplexTheme, theme)
        }
        .fullScreenCover(isPresented: $player.isFullScreen) {
            PlayerScreen()
                .environment(app)
                .environment(\.multiplexTheme, theme)
        }
        .onChange(of: app.player.isFullScreen) { _, isOpen in
            // A sheet left open would keep the player from appearing.
            if isOpen { router.sheet = nil }
        }
    }
}

/// One tab's pages. Banners and the mini player belong to each page, so the page makes room for
/// them and pushed pages keep them.
private struct PageStack<Root: View>: View {
    @Environment(AppModel.self) private var app
    @Binding var path: [AppRoute]
    /// The root puts the notices under a header of its own.
    var hasOwnHeader = false
    @ViewBuilder let root: () -> Root

    var body: some View {
        NavigationStack(path: $path) {
            root()
                .modifier(PageChrome(hasNotices: !hasOwnHeader))
                .navigationDestination(for: AppRoute.self) { route in
                    page(for: route).modifier(PageChrome())
                }
        }
    }

    @ViewBuilder private func page(for route: AppRoute) -> some View {
        switch route {
        case let .item(item): DetailView(item: item)
        case let .hub(title, key): HubPage(title: title, key: key)
        case let .curated(list): CuratedListView(list: list)
        case let .person(person): PersonPage(person: person)
        case .lobby: LobbyView()
        case .watchlist: WatchlistPage()
        case let .category(section, category): CategoryPage(section: section, category: category, app: app)
        case .downloads: DownloadsView()
        case .liveTV: LiveTVView()
        }
    }
}

/// What every page carries: canvas, offline and notice banners at the top, what plays at the bottom.
struct PageChrome: ViewModifier {
    var hasNotices = true
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @State private var isKeyboardUp = false
    @State private var width: CGFloat?

    func body(content: Content) -> some View {
        content
            .environment(\.multiplexTheme, width.map(theme.onPage(width:)) ?? theme)
            .onGeometryChange(for: CGFloat.self) { $0.size.width } action: { width = $0 }
            .multiplexTabBarEdgeProtection()
            .safeAreaInset(edge: .top, spacing: 0) {
                if hasNotices { PageNotices() }
            }
            .safeAreaInset(edge: .bottom, spacing: 0) {
                VStack(spacing: 0) {
                    ConfirmationBanner()
                    // The keyboard lifts it to where the search field floats, and it would sit behind that.
                    if app.player.hasMiniPlayer, !isKeyboardUp {
                        MiniPlayer()
                            .multiplexGlass(in: Capsule(), interactive: true)
                            .padding(.horizontal, theme.edgeInset)
                            .padding(.bottom, theme.gap / 2)
                    }
                }
            }
            .background(theme.palette.canvas.color.ignoresSafeArea())
            .onReceive(NotificationCenter.default.publisher(for: UIResponder.keyboardWillShowNotification)) { _ in
                isKeyboardUp = true
            }
            .onReceive(NotificationCenter.default.publisher(for: UIResponder.keyboardWillHideNotification)) { _ in
                isKeyboardUp = false
            }
    }
}

/// That the server or the network is away, and what else there is to say, under the page's header.
struct PageNotices: View {
    @Environment(AppModel.self) private var app

    var body: some View {
        VStack(spacing: 0) {
            if app.watch.away != nil { ServerNotice() } else if app.connectivity.isOffline { OfflineBanner() }
            NoticeBanner()
        }
        .animation(MultiplexMotion.reducedMotionFade(), value: app.hasServerNotice)
    }
}

/// Quietly says the device has no network. It leaves by itself once there is one again.
private struct OfflineBanner: View {
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        Label {
            Text(AppleScreenCopy.offline)
                .foregroundStyle(theme.palette.textPrimary.color)
        } icon: {
            Image(systemName: "wifi.slash")
                .foregroundStyle(theme.palette.warning.color)
        }
        .font(theme.font(.overline))
        .padding(.horizontal, theme.gap * 0.8)
        .padding(.vertical, theme.gap * 0.45)
        .multiplexGlass(in: Capsule())
        .padding(.vertical, theme.gap / 3)
        .accessibilityAddTraits(.isStaticText)
    }
}
#endif
