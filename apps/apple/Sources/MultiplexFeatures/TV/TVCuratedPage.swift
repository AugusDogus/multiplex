#if os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// The page of a collection or a playlist: what it is, Play, and everything in it. The page keeps the
/// collection's own art, whatever has focus. A playlist of songs lists them, with its cover beside them.
struct TVCuratedPage: View {
    let list: CuratedList
    @State private var items = Loadable<[MediaItem]>.loading
    @State private var confirmingDelete = false
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    private var isMusic: Bool {
        if case let .playlist(playlist) = list { playlist.kind == .audio } else { false }
    }

    var body: some View {
        TVPage(resting: spotlight, isPinned: true) { _ in
            if isMusic { TVCover(path: list.coverPath) }
            ScrollView {
                VStack(alignment: .leading, spacing: theme.gap * 1.5) {
                    VStack(alignment: .leading, spacing: theme.gap) {
                        TVTitleBlock(spotlight: spotlight)
                            .frame(height: TVFrame.shelfTop + TVFrame.gap - TVFrame.inset / 2, alignment: .bottomLeading)
                            .padding(.top, TVFrame.inset / 2)
                        TVListActions(list: PlayList(items.value ?? []), isLoading: items.isLoading) {
                            if case .playlist = list {
                                Button("Delete Playlist", systemImage: "trash") { confirmingDelete = true }
                            }
                        }
                    }
                    .padding(.leading, TVFrame.inset)
                    contents
                }
                .padding(.bottom, TVFrame.inset)
            }
            .scrollIndicators(.hidden)
        }
        .task(id: app.serverReturns) { await load() }
        .confirmationDialog("Delete \"\(list.title)\"?", isPresented: $confirmingDelete, titleVisibility: .visible) {
            if case let .playlist(playlist) = list {
                Button("Delete Playlist", role: .destructive) {
                    Task {
                        if await app.delete(playlist) { app.router.pop() }
                    }
                }
            }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("The playlist is removed from Plex. The items in it stay in your libraries.")
        }
    }

    private var spotlight: TVSpotlight {
        let summary: String? = if case let .collection(collection) = list { collection.summary } else { nil }
        return TVSpotlight(
            title: list.title,
            facts: items.value.map { [PlayList($0).summary] } ?? [],
            summary: summary,
            backdrop: app.artwork(list.backdropPath, width: TVFrame.screenWidth, aspect: MultiplexTokens.Primitive.tileStill)
        )
    }

    @ViewBuilder private var contents: some View {
        switch items {
        case .loading:
            TVSkeletonShelf()
        case let .failed(problem):
            LoadFailure(problem: problem) { Task { await load() } } shapes: { TVSkeletonShelf() }
        case let .loaded(items) where items.isEmpty:
            // Focusable so that focus stays on the page and Back still works from it.
            Text("\(list.title) is empty.")
                .font(theme.font(.caption))
                .foregroundStyle(theme.palette.textSecondary.color)
                .focusable()
                .focusEffectDisabled()
                .padding(.leading, TVFrame.inset)
        case let .loaded(items) where items.contains { $0.type == "track" }:
            TVTrackList(tracks: items, showsArtist: true)
        case let .loaded(items):
            let shape = items.first.map(MultiplexTile.Shape.hub(for:)) ?? .poster
            let columns = shape.aspect.ratio > 1.2 ? 4 : TVFrame.gridColumns
            LazyVGrid(
                columns: Array(repeating: GridItem(.flexible(), spacing: TVFrame.gap, alignment: .top), count: columns),
                alignment: .leading,
                spacing: theme.gap * 1.25
            ) {
                ForEach(items) { TVItemTile(item: $0, shape: shape, width: TVFrame.columnWidth(columns: columns), captioned: true) }
            }
            .padding(.horizontal, TVFrame.inset)
            .focusSection()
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
