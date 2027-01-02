#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// The page of a collection or a playlist: its cover, Play, and every item in it. Playlists list what they
/// hold, in their order; a collection is a grid. Playlists can be deleted here (their library items stay).
struct CuratedListView: View {
    let list: CuratedList
    @State private var items = Loadable<[MediaItem]>.loading
    @State private var confirmingDelete = false
    @State private var topInset: CGFloat = 0
    /// Counts the changes made here, so that nothing read before one is shown after it.
    @State private var changes = 0
    /// The last change on its way. They go one after the other, since each names the entry it goes behind.
    @State private var saving: Task<Bool, Never>?
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.dismiss) private var dismiss
    @Environment(\.horizontalSizeClass) private var sizeClass

    var body: some View {
        Group {
            if let playlist = list.films { rows(of: playlist) } else { page }
        }
        .navigationTitle(list.title)
        .navigationBarTitleDisplayMode(.inline)
        .toolbar {
            if case .playlist = list {
                ToolbarItem(placement: .topBarTrailing) {
                    Button("Delete Playlist", systemImage: "trash", role: .destructive) { confirmingDelete = true }
                }
            }
        }
        .task(id: app.readings) { await load() }
        .refreshable { await load() }
        .confirmationDialog("Delete \"\(list.title)\"?", isPresented: $confirmingDelete, titleVisibility: .visible) {
            if case let .playlist(playlist) = list {
                Button("Delete Playlist", role: .destructive) {
                    Task {
                        if await app.delete(playlist) { dismiss() }
                    }
                }
            }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("The playlist is removed from Plex. The items in it stay in your libraries.")
        }
    }

    private var page: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: theme.gap * 1.4) {
                header
                if case let .collection(collection) = list, let summary = collection.summary, !summary.isEmpty {
                    AboutCard(summary: summary).padding(.horizontal, theme.edgeInset)
                }
                switch items {
                case .loading:
                    skeleton
                case let .failed(problem):
                    LoadFailure(problem: problem) { Task { await load() } } shapes: { skeleton }
                case let .loaded(items):
                    content(items)
                }
            }
            .padding(.bottom, theme.gap * 1.5)
            .background(alignment: .top) { PageBackdrop(path: list.backdropPath, topInset: topInset) }
        }
        .onGeometryChange(for: CGFloat.self) { $0.safeAreaInsets.top } action: { topInset = $0 }
    }

    /// A list of the system's, for its way of dragging rows: it scrolls at the edges, and VoiceOver can do it too.
    private func rows(of playlist: PlexPlaylist) -> some View {
        let canChange = !playlist.smart && items.value?.contains { $0.playlistItemID != nil } == true
        return List {
            Group {
                header.padding(.bottom, theme.gap)
                switch items {
                case .loading:
                    filmRows
                case let .failed(problem):
                    LoadFailure(problem: problem) { Task { await load() } } shapes: { filmRows }
                case let .loaded(items) where items.isEmpty:
                    content(items)
                case let .loaded(items):
                    let hasStills = items.contains(where: PlaylistPicture.isStill)
                    ForEach(Array(items.enumerated()), id: \.element.playlistPlace) { offset, item in
                        PlaylistRow(item: item, number: offset + 1, hasStills: hasStills, remove: canChange ? { remove(item, from: playlist) } : nil)
                    }
                    .onMove { from, gap in if let index = from.first { move(from: index, toGap: gap, in: playlist) } }
                    .moveDisabled(!canChange)
                    // Its menu takes a row out. The system's way would put a red button before every number.
                    .deleteDisabled(true)
                }
            }
            .listRowInsets(EdgeInsets())
            .listRowBackground(Color.clear)
            .listRowSeparator(.hidden)
        }
        .listStyle(.plain)
        .scrollContentBackground(.hidden)
        // Shows the handles.
        .environment(\.editMode, .constant(canChange ? .active : .inactive))
    }

    /// The rows of a playlist of films and episodes.
    private var filmRows: some View {
        let width = theme.gap * 2.6
        return SkeletonRows(picture: CGSize(width: width, height: width / CGFloat(MultiplexTile.Shape.poster.aspect.ratio)), spacing: theme.gap * 0.67, isNumbered: true)
            .padding(.top, theme.gap / 3)
    }

    /// Songs are a list, and anything else here a grid.
    @ViewBuilder private var skeleton: some View {
        if case .playlist = list { SkeletonRows.songs(theme) } else { SkeletonGrid() }
    }

    private func move(from index: Int, toGap gap: Int, in playlist: PlexPlaylist) {
        guard let items = items.value, let move = PlaylistMove(items, from: index, toGap: gap) else { return }
        show(move.items) { await app.move(move, in: playlist) }
    }

    private func remove(_ item: MediaItem, from playlist: PlexPlaylist) {
        guard var left = items.value, let id = item.playlistItemID else { return }
        left.removeAll { $0.playlistItemID == id }
        show(left) { await app.remove(item, id: id, from: playlist) }
    }

    /// Shows a change at once and sends it. Once one is refused, those behind it are not sent, and the server's
    /// own order shows again.
    private func show(_ changed: [MediaItem], save: @escaping () async -> Bool) {
        withAnimation { items = .loaded(changed) }
        changes += 1
        let before = saving
        saving = Task {
            if let before, await !before.value { return false }
            if await save() { return true }
            await load(afterRefusal: true)
            saving = nil
            return false
        }
    }

    private var header: some View {
        let isCompact = CardLayout.isCompact(sizeClass)
        let songs = PlayList(items.value ?? [])
        return VStack(alignment: .leading, spacing: theme.gap) {
            HStack(alignment: .center, spacing: theme.gap) {
                PagePoster(path: list.coverPath, width: isCompact ? theme.gap * 6.2 : theme.posterWidth, shape: list.coverShape, symbol: list.symbol)
                VStack(alignment: .leading, spacing: theme.gap * 0.4) {
                    FlowLayout(spacing: theme.gap / 3) {
                        BadgeLabel(text: list.typeLabel)
                        if let server = app.server { BadgeLabel(text: server.name, outlined: true) }
                    }
                    Text(list.title)
                        .font(isCompact ? theme.font(.body).weight(.semibold) : theme.font(.display))
                        .foregroundStyle(theme.palette.textPrimary.color)
                        .accessibilityAddTraits(.isHeader)
                    if items.value != nil {
                        Text(songs.summary)
                            .font(theme.font(.overline).monospacedDigit())
                            .foregroundStyle(theme.palette.textSecondary.color)
                    } else if items.isLoading {
                        SkeletonLine(font: theme.font(.overline), width: theme.posterWidth * 0.6)
                    }
                }
                .fixedSize(horizontal: false, vertical: true)
                .frame(maxWidth: .infinity, alignment: .leading)
            }
            ListActions(list: songs, isLoading: items.isLoading, title: list.title, link: link)
        }
        .padding(.horizontal, theme.edgeInset)
        .padding(.top, theme.gap)
    }

    /// Playlists belong to one account, so only a collection has a link for others.
    private var link: URL? {
        guard case let .collection(collection) = list else { return nil }
        return MultiplexDeepLink.collection(ratingKey: collection.ratingKey, title: collection.title, server: app.server?.machineIdentifier).webURL
    }

    @ViewBuilder private func content(_ items: [MediaItem]) -> some View {
        let shape = items.first.map(MultiplexTile.Shape.hub(for:)) ?? .poster
        let grid = CardLayout.grid(for: shape, theme: theme, isCompact: CardLayout.isCompact(sizeClass))
        if items.isEmpty {
            Text("\(list.title) is empty.")
                .font(theme.font(.overline))
                .foregroundStyle(theme.palette.textSecondary.color)
                .padding(.horizontal, theme.edgeInset)
        } else if items.contains(where: { $0.type == "track" }) {
            TrackList(tracks: items, showsArtist: true)
        } else {
            LazyVGrid(columns: grid.columns, alignment: .leading, spacing: theme.gap) {
                ForEach(items) { ItemCard(item: $0, shape: shape, width: grid.width) }
            }
            .padding(.horizontal, theme.edgeInset)
        }
    }

    private func load(afterRefusal: Bool = false) async {
        let list = list, known = changes
        for source in AppModel.Source.order(isEmpty: items.value == nil) {
            let next = Loadable(await app.fetch(from: source) { ctx, server throws(PlexError) in
                switch list {
                case let .collection(collection):
                    try await LibraryClient.collectionItems(ctx, server, collection: collection.ratingKey)
                case let .playlist(playlist):
                    try await PlaylistClient.items(ctx, server, playlist: playlist.ratingKey)
                }
            })
            guard afterRefusal || known == changes else { return }
            // A failed reload keeps what is already shown.
            if items.value == nil || next.value != nil { items = next }
        }
    }
}

/// What the account wants to watch. A title the current server has opens its page.
struct WatchlistPage: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.horizontalSizeClass) private var sizeClass

    var body: some View {
        let grid = CardLayout.grid(for: .poster, theme: theme, isCompact: CardLayout.isCompact(sizeClass))
        ScrollView {
            Group {
                if !app.watchlist.isEmpty {
                    LazyVGrid(columns: grid.columns, alignment: .leading, spacing: theme.gap) {
                        ForEach(app.watchlist) { WatchlistCard(entry: $0, width: grid.width) }
                    }
                    .padding(.horizontal, theme.edgeInset)
                } else if app.isWatchlistKnown {
                    Text(AppleScreenCopy.watchlistEmpty)
                        .font(theme.font(.caption))
                        .foregroundStyle(theme.palette.textSecondary.color)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .padding(.horizontal, theme.edgeInset)
                } else if let problem = app.watchlistProblem {
                    PageFailure(problem: problem) { Task { await app.refreshWatchlist() } }
                } else {
                    SkeletonGrid()
                }
            }
            .padding(.vertical, theme.gap / 2)
        }
        .refreshable { await app.refreshWatchlist() }
        .task(id: app.serverReturns) { await app.refreshWatchlist() }
        .navigationTitle(AppleScreenCopy.watchlist)
        .navigationBarTitleDisplayMode(.inline)
    }
}

/// What a library has in one category, sorted as the viewer likes. The library itself stays as it was left.
struct CategoryPage: View {
    let category: LibraryCategory
    @State private var model: LibraryModel
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    init(section: LibrarySection, category: LibraryCategory, app: AppModel) {
        self.category = category
        _model = State(initialValue: LibraryModel(section: section, app: app, category: category))
    }

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: theme.gap / 2) {
                LibraryControls(model: model, hasFilters: false)
                PagedGrid(pages: model.pages, expected: .of(model.section), emptyMessage: LibraryTab.library.emptyMessage, loadMore: model.loadPage)
            }
            .padding(.vertical, theme.gap / 2)
        }
        .cardsWaitWhileMoving()
        .refreshable { await model.refresh() }
        .task { await model.load(.library) }
        .onChange(of: app.readings) { Task { await model.refresh() } }
        .navigationTitle(category.title)
        .navigationBarTitleDisplayMode(.inline)
    }
}
#endif
