#if os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// The signed-in Apple TV app: the system sidebar with the profile, Search, Home, the Watchlist, the pinned
/// libraries, Live TV, All Libraries and Downloads, over each entry's own pages.
public struct TVShell: View {
    @State private var photo: UIImage?
    @State private var isMusicOpen = false
    /// How far down the notice about the server reaches.
    @State private var noticeBottom: CGFloat = 0
    @State private var musicBarRoom: CGFloat = 0
    /// The entry that has been open for a moment. The keyboard of the search page comes later than the page, and
    /// the notice would take the focus from it.
    @State private var settledOn: TVDestination?
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    public init() {}

    public var body: some View {
        @Bindable var router = app.router
        @Bindable var player = app.player
        TabView(selection: $router.destination) {
            leadingTabs
            libraryTabs
            trailingTabs
        }
        .tabViewStyle(.sidebarAdaptable)
        .task(id: app.router.destination) {
            app.viewerAsks()
            settledOn = nil
            do { try await Task.sleep(for: .seconds(2)) } catch { return }
            settledOn = app.router.destination
        }
        .task(id: app.session?.user.thumb) { photo = await ProfilePhoto.tabIcon(app.profilePhoto(app.session?.user.thumb)) }
        .environment(\.serverNoticeBottom, !app.hasServerNotice || isOnKeyboard ? 0 : noticeBottom)
        .environment(\.musicBarRoom, isMusicShown ? musicBarRoom : 0)
        // Right of the title block, one press up from the first row. On the search page the keyboard is there.
        .overlay(alignment: isOnKeyboard ? .bottom : .topTrailing) {
            ServerNotice()
                .disabled(isOnKeyboard && settledOn != .search)
                .frame(width: TVFrame.panel)
                .onGeometryChange(for: CGFloat.self) { $0.frame(in: .global).maxY } action: { noticeBottom = $0 }
                .padding(.trailing, isOnKeyboard ? 0 : TVFrame.inset)
                // As wide as the screen, so that Up finds it from anything below.
                .frame(width: TVFrame.screenWidth, alignment: isOnKeyboard ? .center : .trailing)
                .focusSection()
                .padding(.vertical, TVFrame.tabTop + (isOnKeyboard ? 0 : TVFrame.tabHeight + theme.gap / 2))
                .ignoresSafeArea()
        }
        .overlay(alignment: .bottomTrailing) {
            if isMusicShown {
                MiniPlayer { isMusicOpen = true }
                    .frame(maxWidth: TVFrame.panel)
                    .multiplexGlass(in: Capsule())
                    .onGeometryChange(for: CGFloat.self) { TVFrame.screenHeight - $0.frame(in: .global).minY } action: { musicBarRoom = $0 }
                    .padding(theme.edgeInset)
                    .focusSection()
            }
        }
        .fullScreenCover(isPresented: $player.isFullScreen, onDismiss: dismissedPlayer) {
            PlayerScreen()
                .environment(app)
                .environment(\.multiplexTheme, theme)
        }
        .fullScreenCover(isPresented: $isMusicOpen) {
            TVMusicPlayer()
                .environment(app)
                .environment(\.multiplexTheme, theme)
        }
        .fullScreenCover(item: $router.lightbox) { photo in
            PhotoLightboxView(photo: photo) { router.lightbox = nil }
                .environment(app)
                .environment(\.multiplexTheme, theme)
        }
        .tvPanel(item: $router.sheet) { TVSheetPanel(sheet: $0) }
    }

    @TabContentBuilder<TVDestination> private var leadingTabs: some TabContent<TVDestination> {
        Tab(value: TVDestination.profile) {
            stack(.profile) { TVAccountView() }
        } label: {
            Label {
                Text(app.session?.user.title ?? "Profile")
            } icon: {
                if let photo { Image(uiImage: photo) } else { Image(systemName: "person.crop.circle.fill") }
            }
        }
        Tab("Search", systemImage: "magnifyingglass", value: TVDestination.search, role: .search) {
            // The system draws its search field under its own sidebar button otherwise. Pages opened
            // from the results have no such field.
            stack(.search) { TVSearchView() }
                .padding(.top, app.router.path(for: .search).isEmpty ? TVFrame.safe : 0)
        }
        Tab("Home", systemImage: "house.fill", value: TVDestination.home) {
            stack(.home) { TVHomeView() }
        }
        Tab(AppleScreenCopy.watchlist, systemImage: "bookmark.fill", value: TVDestination.watchlist) {
            stack(.watchlist) { TVWatchlistPage() }
        }
    }

    @TabContentBuilder<TVDestination> private var libraryTabs: some TabContent<TVDestination> {
        ForEach(menuLibraries) { group in
            TabSection {
                ForEach(group.entries) { entry in
                    Tab(entry.title, systemImage: entry.symbol, value: TVDestination.library(entry.ref)) {
                        stack(.library(entry.ref)) { TVLibraryRoot(ref: entry.ref) }
                    }
                }
            } header: {
                Text(group.title)
            }
        }
    }

    @TabContentBuilder<TVDestination> private var trailingTabs: some TabContent<TVDestination> {
        // In a section of its own: the system lists loose entries before every section.
        TabSection {
            Tab("All Libraries", systemImage: "square.stack.fill", value: TVDestination.allLibraries) {
                stack(.allLibraries) { TVLibrariesView() }
            }
            Tab("Downloads", systemImage: "arrow.down.circle.fill", value: TVDestination.downloads) {
                stack(.downloads) { TVDownloadsView(entries: app.downloads.entries) { EmptyView() } }
            }
        } header: {
            Text("More")
        }
    }

    private func stack(_ destination: TVDestination, @ViewBuilder root: () -> some View) -> some View {
        let router = app.router
        return NavigationStack(path: Binding(get: { router.path(for: destination) }, set: { router.setPath($0, for: destination) })) {
            root()
                .navigationDestination(for: AppRoute.self) { TVRoutePage(route: $0) }
        }
    }

    private func dismissedPlayer() {
        if case .video = app.player.presentation { app.closePlayer() }
    }

    private var isMusicShown: Bool {
        if case .music = app.player.presentation { true } else { false }
    }

    private var isOnKeyboard: Bool { app.router.destination == .search && app.router.path(for: .search).isEmpty }

    // MARK: Libraries in the menu

    private struct MenuGroup: Identifiable {
        let title: String
        let id: String
        var entries: [MenuLibrary]
    }

    private struct MenuLibrary: Identifiable {
        let title: String
        let symbol: String
        let ref: LibraryRef
        var id: LibraryRef { ref }
    }

    /// The pinned libraries in Plex's order, or every one on the current server when none is, then
    /// Live TV. With several servers each gets its own group, named after it.
    private var menuLibraries: [MenuGroup] {
        let pinned = app.pinnedSources.compactMap(LibraryRef.init(pin:)).filter { app.section(for: $0) != nil }
        let current = app.server?.machineIdentifier
        let refs = pinned.isEmpty
            ? app.serverLibraries.filter { $0.id == current }.flatMap { server in
                server.sections.map { LibraryRef.section(server: server.id, key: $0.key) }
            }
            : pinned
        let live = app.serverLibraries.filter { $0.hasLiveTV }.map { LibraryRef.liveTV(server: $0.id) }
        var groups: [MenuGroup] = []
        for ref in refs + live {
            guard let id = ref.server, let server = app.servers.first(where: { $0.machineIdentifier == id }) else { continue }
            let section = app.section(for: ref)
            let entry = MenuLibrary(
                title: section?.title ?? MediaKind.liveTV.label,
                symbol: section.map { MediaKind(sectionType: $0.type)?.systemImage ?? "folder" } ?? MediaKind.liveTV.systemImage,
                ref: ref
            )
            if let index = groups.firstIndex(where: { $0.id == id }) {
                groups[index].entries.append(entry)
            } else {
                groups.append(MenuGroup(title: app.servers.count > 1 ? server.name : "Libraries", id: id, entries: [entry]))
            }
        }
        return groups
    }
}

/// A page opened under a sidebar entry.
private struct TVRoutePage: View {
    let route: AppRoute
    @Environment(AppModel.self) private var app

    var body: some View {
        switch route {
        case let .item(item) where item.type == "season": TVSeasonView(season: item)
        case let .item(item): TVDetailView(item: item)
        case let .hub(title, key): TVHubPage(title: title, key: key)
        case let .curated(list): TVCuratedPage(list: list)
        case let .person(person): TVPersonPage(person: person)
        case .lobby: TVLobbyView()
        case .watchlist: TVWatchlistPage()
        case let .category(section, category): TVCategoryPage(section: section, category: category, app: app)
        case let .library(ref): TVLibraryRoot(ref: ref)
        }
    }
}

/// A library or the guide. One on another server makes that server current first.
private struct TVLibraryRoot: View {
    let ref: LibraryRef
    @Environment(AppModel.self) private var app

    var body: some View {
        if ref.server != app.server?.machineIdentifier {
            TVShelfPage(isLoading: true) { TVSkeletonShelves() }
                .task { app.useServer(of: ref) }
        } else if case .liveTV = ref {
            TVGuideView()
        } else if let section = app.section(for: ref) {
            TVLibraryView(ref: ref, section: section, app: app).id(ref)
        } else {
            TVShelfPage(isLoading: true) { TVSkeletonShelves() }
        }
    }
}

/// What this Apple TV has downloaded, ready to play without the server.
struct TVDownloadsView<Controls: View>: View {
    var title: String?
    let entries: [DownloadEntry]
    @ViewBuilder let controls: () -> Controls
    @Environment(AppModel.self) private var app

    var body: some View {
        TVGridPage(title: title, notice: entries.isEmpty ? .message(Self.empty) : nil, resting: entries.first.map(spotlight)) {
            controls().buttonStyle(TVChipStyle())
        } trailing: {
            EmptyView()
        } content: {
            ForEach(entries) { entry in
                TVTile(
                    label: [entry.item.detailTitle, entry.item.detailSubtitle].compactMap { $0 }.joined(separator: ", "),
                    artwork: app.artwork(entry.item.posterPath, width: TVFrame.still, aspect: MultiplexTile.Shape.poster.aspect, from: app.server(of: entry)),
                    shape: .poster,
                    width: TVFrame.columnWidth(),
                    progress: app.progress(of: entry),
                    caption: TVCaption(title: entry.item.detailTitle, detail: status(entry)),
                    spotlight: spotlight(entry)
                ) {
                    if entry.isComplete { app.playDownloaded(entry) } else if entry.status.isFailed { app.downloads.retryDownload(key: entry.key) }
                }
                .contextMenu {
                    if entry.isComplete {
                        Button("Delete Download", systemImage: "trash", role: .destructive) { app.downloads.deleteDownload(key: entry.key) }
                    } else if entry.status.isFailed {
                        Button(entry.status == .removed ? "Download Again" : "Resume Download", systemImage: "arrow.clockwise") { app.downloads.retryDownload(key: entry.key) }
                        Button("Delete Download", systemImage: "trash", role: .destructive) { app.downloads.deleteDownload(key: entry.key) }
                    } else {
                        Button("Cancel Download", systemImage: "stop.circle") { app.downloads.deleteDownload(key: entry.key) }
                    }
                }
            }
        }
    }

    private static var empty: String { "Nothing downloaded. Hold a movie or episode, then choose Download, to watch it here without a connection." }

    private func spotlight(_ entry: DownloadEntry) -> TVSpotlight { app.spotlight(for: entry.item, on: app.server(of: entry)) }

    private func status(_ entry: DownloadEntry) -> String {
        switch entry.status {
        case let .completed(_, byteCount): entry.item.downloadLine(byteCount: byteCount)
        // One line is all there is room for.
        case .removed: "Removed · Download again"
        case .failed: "Download failed"
        case .queued, .preparing, .downloading: app.standing(of: entry)
        }
    }
}
#endif
