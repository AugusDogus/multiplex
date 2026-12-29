#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Every item in one collection or playlist. Audio playlists list as tracks; everything else is a
/// grid. Playlists can be deleted here (their library items stay).
struct CuratedListView: View {
    let list: CuratedList
    @State private var items = Loadable<[MediaItem]>.loading
    @State private var confirmingDelete = false
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.dismiss) private var dismiss
    @Environment(\.horizontalSizeClass) private var sizeClass

    var body: some View {
        ScrollView {
            switch items {
            case .loading:
                SkeletonGrid()
            case let .failed(problem):
                LoadFailure(problem: problem) { Task { await load() } }
            case let .loaded(items):
                content(items)
            }
        }
        .contentMargins(.vertical, theme.gap / 2, for: .scrollContent)
        .navigationTitle(list.title)
        .navigationBarTitleDisplayMode(.inline)
        .toolbar {
            if case let .collection(collection) = list, let link = link(to: collection) {
                ToolbarItem(placement: .topBarTrailing) { ShareLink(item: link, subject: Text(collection.title)) }
            }
            if case .playlist = list {
                ToolbarItem(placement: .topBarTrailing) {
                    Button("Delete Playlist", systemImage: "trash", role: .destructive) { confirmingDelete = true }
                }
            }
        }
        .task { await load() }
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

    private func link(to collection: PlexCollection) -> URL? {
        MultiplexDeepLink.collection(ratingKey: collection.ratingKey, title: collection.title, server: app.server?.machineIdentifier).webURL
    }

    @ViewBuilder private func content(_ items: [MediaItem]) -> some View {
        let shape = items.first.map(MultiplexTile.Shape.hub(for:)) ?? .poster
        let grid = CardLayout.grid(for: shape, theme: theme, isCompact: CardLayout.isCompact(sizeClass))
        VStack(alignment: .leading, spacing: theme.gap / 2) {
            Text(MediaFormat.itemCount(items.count))
                .font(theme.font(.overline).monospacedDigit())
                .foregroundStyle(theme.palette.textSecondary.color)
                .padding(.horizontal, theme.edgeInset)
            if items.contains(where: { $0.type == "track" }) {
                TrackList(tracks: items)
            } else {
                LazyVGrid(columns: grid.columns, alignment: .leading, spacing: theme.gap) {
                    ForEach(items) { ItemCard(item: $0, shape: shape, width: grid.width) }
                }
                .padding(.horizontal, theme.edgeInset)
            }
        }
    }

    private func load() async {
        let list = list
        items = Loadable(await app.fetch { ctx, server throws(PlexError) in
            switch list {
            case let .collection(collection):
                try await LibraryClient.collectionItems(ctx, server, collection: collection.ratingKey)
            case let .playlist(playlist):
                try await PlaylistClient.items(ctx, server, playlist: playlist.ratingKey)
            }
        })
    }
}
#endif
