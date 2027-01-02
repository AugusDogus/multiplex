#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Home: open Watch Together rooms, Continue Watching, the Watchlist, then the server's own home
/// hubs under Plex's titles.
struct HomeView: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.scenePhase) private var scenePhase

    var body: some View {
        ScrollView {
            LazyVStack(alignment: .leading, spacing: theme.gap * 1.6) {
                if app.isWaiting {
                    SkeletonShelves()
                } else {
                    shelves
                }
            }
            .padding(.vertical, theme.gap / 2)
        }
        .refreshable { await app.refresh() }
        .task(id: RoomWatch(user: app.session?.user.uuid, isActive: scenePhase == .active)) {
            if scenePhase == .active { await app.room.watchRooms() }
        }
        .navigationTitle("Home")
        .navigationBarTitleDisplayMode(.inline)
        .toolbar(removing: .title)
        .toolbar {
            ToolbarItem(placement: .topBarLeading) {
                HStack(spacing: theme.gap / 2) {
                    MultiplexLogo(size: theme.size(.title))
                    Text("Multiplex")
                        .font(theme.font(.caption).weight(.semibold))
                }
                .foregroundStyle(theme.palette.textPrimary.color)
                .fixedSize()
                .accessibilityElement(children: .ignore)
                .accessibilityLabel("Multiplex")
                .accessibilityAddTraits(.isHeader)
            }
            .sharedBackgroundVisibility(.hidden)
        }
    }

    @ViewBuilder private var shelves: some View {
        if !app.room.rooms.isEmpty {
            MultiplexShelf(WatchTogetherCopy.title, items: app.room.rooms) { RoomCard(room: $0) }
        }
        if !app.continueWatching.isEmpty {
            MultiplexShelf("Continue Watching", items: app.continueWatching) { item in
                ItemCard(item: item, action: { resume(item) })
            }
        }
        if !app.watchlist.isEmpty {
            MultiplexShelf("Watchlist", items: app.watchlist) { WatchlistCard(entry: $0) }
        }
        ForEach(app.homeHubs) { HubShelf(hub: $0) }
        // Only a server that answers can say that it has nothing.
        if isEmpty, app.watch.away != nil {
            PageFailure(problem: nil) { app.viewerAsks() }
        } else if isEmpty, !app.hasHomeAnswered {
            SkeletonShelves()
        } else if isEmpty {
            Text("Nothing on \(app.server?.name ?? "this server") yet. Add something in Plex and it shows up here.")
                .font(theme.font(.caption))
                .foregroundStyle(theme.palette.textSecondary.color)
                .padding(.horizontal, theme.edgeInset)
        }
    }

    private var isEmpty: Bool {
        app.room.rooms.isEmpty && app.continueWatching.isEmpty && app.watchlist.isEmpty && app.homeHubs.isEmpty
    }

    /// Asks what to do first. A song has no place to choose, so it plays straight away.
    private func resume(_ item: MediaItem) {
        if item.isShortSong { app.play(item) } else { app.router.sheet = .continueWatching(item) }
    }
}

/// One hub as a row. Its title opens the full grid when the server has more.
struct HubShelf: View {
    let hub: SearchHub
    @Environment(AppModel.self) private var app

    var body: some View {
        MultiplexShelf(hub.title, items: hub.items, onSeeAll: seeAll) { item in
            ItemCard(item: item, shape: .hub(for: item))
        }
    }

    private var seeAll: (() -> Void)? {
        guard hub.hasFullList, let key = hub.key else { return nil }
        return { app.router.push(.hub(title: hub.title, key: key)) }
    }
}

/// A hub's full list as a grid.
struct HubPage: View {
    let title: String
    let key: String
    @State private var pages = PagedItems()
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        ScrollView {
            PagedGrid(pages: pages, emptyMessage: "Nothing here yet.", loadMore: load)
                .padding(.vertical, theme.gap / 2)
        }
        .task(id: app.serverReturns) { if !pages.isAnswered || pages.failure != nil { await load() } }
        .navigationTitle(title)
        .navigationBarTitleDisplayMode(.inline)
    }

    private func load() async {
        await pages.fill(lastTime: { await page($0, from: .lastTime) }, server: { await page($0, from: .server) })
    }

    private func page(_ start: Int, from source: AppModel.Source) async -> Result<LibraryPage, PlexError> {
        await app.fetch(from: source) { ctx, server throws(PlexError) in
            try await LibraryClient.hubPage(ctx, server, key: key, start: start)
        }
    }
}

/// Card grid over `PagedItems`, with skeletons, failure and empty states.
struct PagedGrid: View {
    let pages: PagedItems
    /// What the items look like, as far as that is known before they are here.
    var expected: MultiplexTile.Shape = .poster
    let emptyMessage: String
    let loadMore: () async -> Void
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.horizontalSizeClass) private var sizeClass

    var body: some View {
        let shape = pages.items.first.map(MultiplexTile.Shape.hub(for:)) ?? .poster
        let grid = CardLayout.grid(for: shape, theme: theme, isCompact: CardLayout.isCompact(sizeClass))
        VStack(spacing: theme.gap) {
            if pages.items.isEmpty, pages.failure == nil {
                if pages.total == 0 {
                    Text(emptyMessage)
                        .font(theme.font(.overline))
                        .foregroundStyle(theme.palette.textSecondary.color)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .padding(.horizontal, theme.edgeInset)
                } else {
                    SkeletonGrid(shape: expected)
                }
            }
            LazyVGrid(columns: grid.columns, alignment: .leading, spacing: theme.gap) {
                ForEach(pages.items) { item in
                    ItemCard(item: item, shape: shape, width: grid.width)
                        .onAppear {
                            if item.ratingKey == pages.items.last?.ratingKey { Task { await loadMore() } }
                        }
                }
            }
            .padding(.horizontal, theme.edgeInset)
            if pages.isLoading, !pages.items.isEmpty {
                ProgressView().accessibilityLabel("Loading more")
            }
            if let failure = pages.failure {
                if pages.items.isEmpty {
                    PageFailure(problem: failure) { Task { await loadMore() } }
                } else {
                    LoadFailure(problem: failure) { Task { await loadMore() } } shapes: { Color.clear.frame(height: 0) }
                }
            }
        }
    }
}
#endif
