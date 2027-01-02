#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Home: open Watch Together rooms, Continue Watching, then the server's own home hubs under Plex's titles.
struct HomeView: View {
    private enum Row: Hashable {
        case rooms, resuming
        case hub(SearchHub.ID)
    }

    @State private var rows = SettledRows<Row>()
    @State private var seen: Set<Row> = []
    /// Nobody sees the page, so every row can take its place.
    @State private var isAway = false
    @State private var isScrolled = false
    @State private var position = ScrollPosition(edge: .top)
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
        .scrollPosition($position)
        .onScrollGeometryChange(for: Bool.self) { $0.contentOffset.y + $0.contentInsets.top > theme.gap } action: { isScrolled = $1 }
        .cardsWaitWhileMoving()
        .refreshable {
            await app.refresh()
            // Whoever pulls asks for what is new.
            rows.takeAll()
        }
        .onChange(of: there, initial: true) { _, now in rows.settle(now, seen: isAway ? [] : seen) }
        .onAppear { isAway = false }
        .onDisappear { leave() }
        .onChange(of: scenePhase) { if scenePhase == .background { leave() } else { isAway = false } }
        .modifier(FetchesAhead(items: firstOfEveryRow))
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
                // It has no ground of its own, and would stand on the posters.
                .opacity(isScrolled ? 0 : 1)
                .animation(MultiplexMotion.reducedMotionFade(), value: isScrolled)
                .accessibilityElement(children: .ignore)
                .accessibilityLabel("Multiplex")
                .accessibilityAddTraits(.isHeader)
            }
            .sharedBackgroundVisibility(.hidden)
            if rows.waiting.contains(.rooms) {
                ToolbarItem(placement: .topBarTrailing) {
                    Button(WatchTogetherCopy.title, systemImage: "person.2.fill") {
                        withAnimation(MultiplexMotion.transition) {
                            rows.takeAll()
                            position.scrollTo(edge: .top)
                        }
                    }
                    .badge(app.room.rooms.count)
                }
                ToolbarSpacer(.fixed, placement: .topBarTrailing)
            }
            ToolbarItem(placement: .topBarTrailing) {
                Button(AppleScreenCopy.watchlist, systemImage: "bookmark") { app.router.push(.watchlist) }
            }
        }
    }

    /// The rows there are now, in the order they belong in.
    private var there: [Row] {
        (app.room.rooms.isEmpty ? [] : [.rooms]) + (app.continueWatching.isEmpty ? [] : [.resuming]) + app.homeHubs.map { .hub($0.id) }
    }

    private func leave() {
        isAway = true
        rows.takeAll()
    }

    private var firstOfEveryRow: [MediaItem] {
        Array(app.continueWatching.prefix(FetchesAhead.across)) + app.homeHubs.flatMap { $0.items.prefix(FetchesAhead.across) }
    }

    @ViewBuilder private var shelves: some View {
        ForEach(rows.shown, id: \.self) { row in
            shelf(of: row)
                .onScrollVisibilityChange(threshold: 0.01) { isSeen in
                    if isSeen { seen.insert(row) } else { seen.remove(row) }
                }
        }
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

    @ViewBuilder private func shelf(of row: Row) -> some View {
        switch row {
        case .rooms:
            MultiplexShelf(WatchTogetherCopy.title, items: app.room.rooms) { RoomCard(room: $0) }
        case .resuming:
            MultiplexShelf("Continue Watching", items: app.continueWatching) { item in
                ItemCard(item: item, action: { resume(item) })
            }
            .modifier(FetchesAhead(items: app.continueWatching))
        case let .hub(id):
            if let hub = app.homeHubs.first(where: { $0.id == id }) { HubShelf(hub: hub) }
        }
    }

    private var isEmpty: Bool { there.isEmpty }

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
        .modifier(FetchesAhead(items: hub.items))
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
        .cardsWaitWhileMoving()
        .refreshable { await pages.refresh { await page($0, from: .server) } }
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
    /// Where each title stands.
    @State private var places: [String: Int] = [:]
    /// From where on pictures are fetched before they are scrolled to.
    @State private var ahead = 0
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
                        .onAppear { if let place = places[item.ratingKey] { reached(place) } }
                }
            }
            .padding(.horizontal, theme.edgeInset)
            .onChange(of: pages.items.map(\.ratingKey), initial: true) { _, keys in
                places = Dictionary(keys.enumerated().map { ($1, $0) }, uniquingKeysWith: { first, _ in first })
                reached(0)
            }
            .modifier(FetchesAhead(items: Array(pages.items.dropFirst(ahead).prefix(Self.ahead)), shape: shape, width: grid.width))
            if pages.isLoading, !pages.items.isEmpty, !pages.isOutdated {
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

    /// About two screens of a phone.
    private static let ahead = 18

    /// The tile at `place` came into view: what follows is fetched, and the next page before its end is reached.
    private func reached(_ place: Int) {
        // In steps, as every tile of a row comes at once.
        let next = (place / Self.ahead + 1) * Self.ahead
        if ahead != next { ahead = next }
        if pages.hasMore, !pages.items.isEmpty, !pages.isOutdated, place >= pages.items.count - Self.ahead { Task { await loadMore() } }
    }
}

/// Fetches the pictures of `items` before their tiles are scrolled to.
struct FetchesAhead: ViewModifier {
    /// A row shows this many at first, wherever it is.
    static let across = 4

    let items: [MediaItem]
    /// `nil` for the shape a row gives each of them.
    var shape: MultiplexTile.Shape?
    /// `nil` for the width on a shelf.
    var width: CGFloat?
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale
    @Environment(\.horizontalSizeClass) private var sizeClass

    func body(content: Content) -> some View {
        let isCompact = CardLayout.isCompact(sizeClass)
        content.task(id: urls(isCompact: isCompact)) { await PictureStore.shared.fetchAhead(urls(isCompact: isCompact)) }
    }

    private func urls(isCompact: Bool) -> [URL] {
        // Nothing is measured yet in the first moment, and every width is another picture.
        guard theme.viewportWidth > 0 else { return [] }
        return items.compactMap { item in
            let shape = shape ?? .hub(for: item)
            let width = width ?? MultiplexTile.width(for: shape, theme: theme, isCompact: isCompact)
            return app.artwork(ItemTile.artworkPath(for: item, shape: shape), width: width * displayScale, aspect: shape.aspect)
        }
    }
}
#endif
