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
    @Environment(\.horizontalSizeClass) private var sizeClass

    var body: some View {
        ScrollView {
            LazyVStack(alignment: .leading, spacing: theme.gap * 1.6) {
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
                if isEmpty {
                    Text("Nothing on \(app.server?.name ?? "this server") yet. Add something in Plex and it shows up here.")
                        .font(theme.font(.caption))
                        .foregroundStyle(theme.palette.textSecondary.color)
                        .padding(.horizontal, theme.edgeInset)
                }
            }
            .padding(.vertical, theme.gap / 2)
        }
        .refreshable { await app.refresh() }
        .task(id: app.session?.user.uuid) { await app.room.refreshRooms() }
        .onChange(of: scenePhase) { _, phase in
            // Friends open rooms while the app is away.
            if phase == .active { Task { await app.room.refreshRooms() } }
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

    private var isEmpty: Bool {
        app.room.rooms.isEmpty && app.continueWatching.isEmpty && app.watchlist.isEmpty && app.homeHubs.isEmpty
    }

    /// A phone asks what to do first; wider screens play straight away, like v1.
    private func resume(_ item: MediaItem) {
        if CardLayout.isCompact(sizeClass) {
            app.router.sheet = .continueWatching(item)
        } else if item.playable == nil {
            app.open(item)
        } else {
            app.play(item)
        }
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

extension MultiplexTile.Shape {
    /// Hubs show posters throughout; only square art and photos keep their own shape.
    static func hub(for item: MediaItem) -> MultiplexTile.Shape {
        switch item.type {
        case "artist", "album", "track": .album
        case "photo", "photoalbum": .photo
        case "clip": .still
        default: .poster
        }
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
        .task { if pages.items.isEmpty { await load() } }
        .navigationTitle(title)
        .navigationBarTitleDisplayMode(.inline)
    }

    private func load() async {
        await pages.loadNext { start in
            await app.fetch { ctx, server throws(PlexError) in
                try await LibraryClient.hubPage(ctx, server, key: key, start: start)
            }
        }
    }
}

/// Items that load a page at a time as they are scrolled to.
@MainActor
@Observable
final class PagedItems {
    private(set) var items: [MediaItem] = []
    /// `nil` until the first page answers.
    private(set) var total: Int?
    private(set) var failure: String?
    private(set) var isLoading = false
    @ObservationIgnored private var generation = 0

    var hasMore: Bool { total.map { items.count < $0 } ?? true }

    func reset() {
        generation += 1
        items = []
        total = nil
        failure = nil
        isLoading = false
    }

    func loadNext(_ page: (Int) async -> Result<LibraryPage, PlexError>) async {
        guard !isLoading, hasMore else { return }
        let current = generation
        isLoading = true
        failure = nil
        let result = await page(items.count)
        guard current == generation else { return }
        isLoading = false
        switch result {
        case let .success(loaded):
            let known = Set(items.map(\.ratingKey))
            let fresh = loaded.items.filter { !known.contains($0.ratingKey) }
            items += fresh
            // A server that repeats itself has nothing more to give.
            total = fresh.isEmpty ? items.count : max(loaded.totalSize, items.count)
        case .failure(.cancelled):
            break
        case let .failure(error):
            failure = error.userFacingMessage
        }
    }

    /// Replaces what is shown with a fresh first page, keeping the old one until it arrives.
    func refresh(_ page: (Int) async -> Result<LibraryPage, PlexError>) async {
        generation += 1
        let current = generation
        isLoading = false
        guard case let .success(loaded) = await page(0), current == generation else { return }
        items = loaded.items
        total = max(loaded.totalSize, items.count)
    }
}

/// Card grid over `PagedItems`, with skeletons, failure and empty states.
struct PagedGrid: View {
    let pages: PagedItems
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
                    SkeletonGrid()
                }
            }
            LazyVGrid(columns: grid.columns, spacing: theme.gap) {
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
                LoadFailure(message: failure) { Task { await loadMore() } }
            }
        }
    }
}
#endif
