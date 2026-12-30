#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// The page of a collection or a playlist: its cover, Play, and every item in it. Playlists of songs
/// list as tracks; everything else is a grid. Playlists can be deleted here (their library items stay).
struct CuratedListView: View {
    let list: CuratedList
    @State private var items = Loadable<[MediaItem]>.loading
    @State private var confirmingDelete = false
    @State private var topInset: CGFloat = 0
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.dismiss) private var dismiss
    @Environment(\.horizontalSizeClass) private var sizeClass

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: theme.gap * 1.4) {
                header
                if case let .collection(collection) = list, let summary = collection.summary, !summary.isEmpty {
                    AboutCard(summary: summary).padding(.horizontal, theme.edgeInset)
                }
                switch items {
                case .loading:
                    SkeletonGrid()
                case let .failed(problem):
                    LoadFailure(problem: problem) { Task { await load() } } shapes: { SkeletonGrid() }
                case let .loaded(items):
                    content(items)
                }
            }
            .padding(.bottom, theme.gap * 1.5)
            .background(alignment: .top) { PageBackdrop(path: list.backdropPath, topInset: topInset) }
        }
        .onGeometryChange(for: CGFloat.self) { $0.safeAreaInsets.top } action: { topInset = $0 }
        .navigationTitle(list.title)
        .navigationBarTitleDisplayMode(.inline)
        .toolbar {
            if case .playlist = list {
                ToolbarItem(placement: .topBarTrailing) {
                    Button("Delete Playlist", systemImage: "trash", role: .destructive) { confirmingDelete = true }
                }
            }
        }
        .task(id: app.serverReturns) { await load() }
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

    private func load() async {
        let list = list
        for source in AppModel.Source.order(isEmpty: items.value == nil) {
            let next = Loadable(await app.fetch(from: source) { ctx, server throws(PlexError) in
                switch list {
                case let .collection(collection):
                    try await LibraryClient.collectionItems(ctx, server, collection: collection.ratingKey)
                case let .playlist(playlist):
                    try await PlaylistClient.items(ctx, server, playlist: playlist.ratingKey)
                }
            })
            // A failed reload keeps what is already shown.
            if items.value == nil || next.value != nil { items = next }
        }
    }
}
#endif
