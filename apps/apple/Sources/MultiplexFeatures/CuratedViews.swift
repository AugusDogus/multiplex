#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// A server-curated list the Library tab drills into: a collection or a playlist.
enum CuratedList: Hashable, Sendable {
    case collection(PlexCollection)
    case playlist(PlexPlaylist)

    var title: String {
        switch self {
        case let .collection(collection): collection.title
        case let .playlist(playlist): playlist.title
        }
    }
}

extension MultiplexTile.Shape {
    /// The tile shape a mixed list (hub, collection, playlist) uses for one item.
    static func curated(for item: MediaItem) -> MultiplexTile.Shape {
        switch item.type {
        case "episode", "clip": .still
        case "artist", "album", "track": .album
        case "photo", "photoalbum": .photo
        default: .poster
        }
    }
}

/// What a library section's server curates beside its full grid.
struct SectionCuration: Equatable, Sendable {
    var hubs: [SearchHub] = []
    var collections: [PlexCollection] = []
}

/// Section hubs, collections and playlists above one library's grid. Each shelf shows only
/// when the server has something for it, so a plain library looks unchanged.
struct SectionCurationShelves: View {
    let curation: SectionCuration
    let playlists: [PlexPlaylist]
    let reveal: (MediaItem) -> Void
    let browse: (CuratedList) -> Void
    let invite: (MediaItem) -> Void
    /// Reloads `curation` after a watched-state change, since hubs hold their own item copies.
    let onChange: @MainActor () async -> Void

    var body: some View {
        ForEach(curation.hubs) { hub in
            MultiplexShelf(hub.title, items: Array(hub.items.prefix(16))) { item in
                ItemTile(item: item, shape: .curated(for: item)) { reveal(item) }
                    .mediaItemMenu(item, details: { reveal(item) }, invite: { invite(item) }, onChange: onChange)
            }
        }
        if !curation.collections.isEmpty {
            MultiplexShelf("Collections", items: curation.collections) { collection in
                CuratedTile(
                    title: collection.title,
                    subtitle: collection.childCount.map(MediaFormat.itemCount),
                    artworkPath: collection.thumb ?? collection.art
                ) { browse(.collection(collection)) }
            }
        }
        if !playlists.isEmpty {
            MultiplexShelf("Playlists", items: playlists) { playlist in
                CuratedTile(
                    title: playlist.title,
                    subtitle: playlist.leafCount.map(MediaFormat.itemCount),
                    artworkPath: playlist.composite ?? playlist.thumb
                ) { browse(.playlist(playlist)) }
            }
        }
    }
}

/// Poster tile for a collection or playlist.
struct CuratedTile: View {
    let title: String
    let subtitle: String?
    let artworkPath: String?
    let action: () -> Void
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var horizontalSizeClass
    #endif

    var body: some View {
        let isCompact: Bool = {
            #if os(iOS)
            return horizontalSizeClass == .compact
            #else
            return false
            #endif
        }()
        let width = MultiplexTile.width(for: .poster, theme: theme, isCompact: isCompact)
        MultiplexTile(
            title: title,
            subtitle: subtitle,
            artwork: app.artwork(artworkPath, width: width * displayScale, aspect: MultiplexTile.Shape.poster.aspect),
            shape: .poster,
            action: action
        )
    }
}

/// A Discover Watchlist entry on Home. Opens the matching library item when the current server
/// has one; otherwise it reads as not in your libraries.
struct WatchlistTile: View {
    let entry: WatchlistItem
    let open: (MediaItem) -> Void
    @Environment(AppModel.self) private var app

    var body: some View {
        let local = app.libraryItem(for: entry)
        let subtitle: String? = local == nil ? "Not in your libraries" : entry.year.map { String($0) }
        CuratedTile(
            title: entry.title,
            subtitle: subtitle,
            artworkPath: local?.thumb ?? entry.thumb
        ) {
            if let local { open(local) }
        }
        .contextMenu {
            if let local {
                Button("Details", systemImage: "info.circle") { open(local) }
            }
            Button("Remove from Watchlist", systemImage: "bookmark.slash") {
                Task { await app.removeFromWatchlist(entry) }
            }
        }
    }
}

/// Adds or removes a movie or show on the account's Plex Watchlist. Hidden for items Discover
/// cannot match (no Plex agent GUID, or not a movie or show).
struct WatchlistToggleButton: View {
    let item: MediaItem
    @Environment(AppModel.self) private var app

    var body: some View {
        if app.canWatchlist(item) {
            let isOn = app.isOnWatchlist(item)
            let hint: String = isOn ? "Removes it from your Plex Watchlist" : "Saves it to your Plex Watchlist"
            Button(isOn ? "On Watchlist" : "Watchlist", systemImage: isOn ? "bookmark.fill" : "bookmark") {
                Task { await app.toggleWatchlist(item) }
            }
            .multiplexGlassButton()
            .disabled(app.watchlistChangeInFlight != nil)
            .accessibilityLabel(isOn ? "On Watchlist" : "Add to Watchlist")
            .accessibilityHint(hint)
        }
    }
}

/// Adds a playable item to an existing playlist of its kind, or to a new one.
struct PlaylistMenu: View {
    let item: MediaItem
    @State private var isNaming = false
    @State private var newTitle = ""
    @Environment(AppModel.self) private var app

    var body: some View {
        if let kind = PlexPlaylist.kind(for: item) {
            Menu {
                ForEach(app.playlists(of: kind).filter { !$0.smart }) { playlist in
                    Button(playlist.title, systemImage: "list.bullet") {
                        Task { await app.add(item, to: playlist) }
                    }
                }
                Button("New Playlist", systemImage: "plus") {
                    newTitle = item.title
                    isNaming = true
                }
            } label: {
                Label("Add to Playlist", systemImage: "text.badge.plus")
            }
            .multiplexGlassButton()
            .alert("New Playlist", isPresented: $isNaming) {
                TextField("Playlist name", text: $newTitle)
                Button("Create") {
                    let title = newTitle
                    Task { await app.createPlaylist(titled: title, with: item) }
                }
                .disabled(newTitle.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
                Button("Cancel", role: .cancel) {}
            } message: {
                Text("\"\(item.title)\" will be its first item.")
            }
        }
    }
}

/// Every item in one collection or playlist. Audio playlists list as tracks; everything else
/// is a poster grid. Playlists can be deleted here (their library items stay).
struct CuratedListView: View {
    let list: CuratedList
    let reveal: (MediaItem) -> Void
    @State private var items: [MediaItem] = []
    @State private var isLoading = true
    @State private var confirmingDelete = false
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.dismiss) private var dismiss
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var horizontalSizeClass
    #endif

    var body: some View {
        let isCompact: Bool = {
            #if os(iOS)
            return horizontalSizeClass == .compact
            #else
            return false
            #endif
        }()
        // Lists are usually one kind (movies, episodes, photos); the first item sets the grid.
        let shape = items.first.map(MultiplexTile.Shape.curated(for:)) ?? .poster
        let spacing = isCompact ? theme.compactGap : theme.gap
        let posterWidth = isCompact ? theme.compactGridPosterWidth : theme.posterWidth
        let columns: [GridItem] = isCompact && shape == .poster
            ? Array(
                repeating: GridItem(.fixed(posterWidth), spacing: spacing, alignment: .top),
                count: MultiplexTheme.compactPostersPerRow
            )
            : [GridItem(
                .adaptive(minimum: shape == .poster ? posterWidth : MultiplexTile.width(for: shape, theme: theme, isCompact: isCompact)),
                spacing: spacing,
                alignment: .top
            )]

        ScrollView {
            LazyVStack(alignment: .leading, spacing: theme.gap) {
                header
                    .padding(.horizontal, theme.edgeInset)
                if items.contains(where: { $0.type == "track" }) {
                    TrackList(tracks: items)
                } else {
                    LazyVGrid(columns: columns, alignment: .leading, spacing: theme.gap * 0.75) {
                        ForEach(items) { item in
                            let itemShape = MultiplexTile.Shape.curated(for: item)
                            ItemTile(item: item, shape: itemShape, width: isCompact && itemShape == .poster ? posterWidth : nil) {
                                reveal(item)
                            }
                        }
                    }
                    .padding(.horizontal, theme.edgeInset)
                }
                if !isLoading, items.isEmpty {
                    Text("\(list.title) is empty.")
                        .font(theme.font(.body))
                        .foregroundStyle(theme.palette.textSecondary.color)
                        .padding(.horizontal, theme.edgeInset)
                }
            }
            .padding(.vertical, theme.gap / 2)
        }
        .background(theme.palette.canvas.color.ignoresSafeArea())
        .navigationTitle(list.title)
        .task(id: list) { await load() }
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
        HStack(alignment: .firstTextBaseline, spacing: theme.gap / 2) {
            Text(MediaFormat.itemCount(items.count))
                .font(theme.font(.caption).monospacedDigit())
                .foregroundStyle(theme.palette.textSecondary.color)
            Spacer(minLength: 0)
            if case .playlist = list {
                Button("Delete Playlist", systemImage: "trash", role: .destructive) {
                    confirmingDelete = true
                }
                .font(theme.font(.caption))
                .multiplexGlassButton()
            }
        }
    }

    private func load() async {
        isLoading = true
        defer { isLoading = false }
        switch list {
        case let .collection(collection):
            items = await app.items(in: collection)
        case let .playlist(playlist):
            items = await app.items(in: playlist)
        }
    }
}

extension MediaKind {
    /// The playlist kind that holds this kind's items, or `nil` for Live TV.
    var playlistKind: PlexPlaylist.Kind? {
        switch self {
        case .movies, .tv: .video
        case .music: .audio
        case .photos: .photo
        case .liveTV: nil
        }
    }
}
#endif
