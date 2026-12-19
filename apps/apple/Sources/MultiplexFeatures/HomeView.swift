#if os(iOS) || os(tvOS)
import Foundation
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

private enum HomeSubRoute: Hashable {
    case liveTV
    case music
    case photos
    case downloads
}

/// Home tab: Continue Watching, sharp Retina featured hero, 1-tap access to Live TV, Music,
/// Photos, and Offline Downloads, plus quick shelves across every media kind.
public struct HomeView: View {
    @State private var path = NavigationPath()
    @State private var lightbox: MediaItem?
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    public init() {}

    public var body: some View {
        NavigationStack(path: $path) {
            ScrollView {
                LazyVStack(alignment: .leading, spacing: theme.gap) {
                    if let featured = featuredItem {
                        FeaturedHero(item: featured, reveal: { open($0) })
                    }

                    quickAccessBar

                    if !app.continueWatching.isEmpty {
                        MultiplexShelf("Continue Watching", items: app.continueWatching) { item in
                            ItemTile(item: item, shape: .still) {
                                if item.playable != nil {
                                    app.play(item)
                                } else {
                                    open(item)
                                }
                            }
                            .contextMenu {
                                Button("Details", systemImage: "info.circle") { open(item) }
                                if item.playable != nil {
                                    Button("Watch Together", systemImage: "person.2.fill") {
                                        Task { await app.room.start(watching: item) }
                                    }
                                }
                                Button("Mark Watched", systemImage: "checkmark") {
                                    Task { await app.setWatched(true, for: item) }
                                }
                            }
                        }
                    }

                    let onNowAirings = app.guide.filter(\.onAir)
                    if !onNowAirings.isEmpty {
                        MultiplexShelf("Live TV On Now", items: Array(onNowAirings.prefix(12))) { airing in
                            ItemTile(item: airing.item, shape: .channel) {
                                app.play(airing.item)
                            }
                        }
                    }

                    let downloaded = app.downloads.completedEntries.map(\.item)
                    if !downloaded.isEmpty {
                        MultiplexShelf("Downloaded", items: downloaded) { item in
                            ItemTile(item: item, shape: item.type == "episode" ? .still : .poster) {
                                app.play(item)
                            }
                        }
                    }

                    ForEach(quickMediaKinds, id: \.self) { kind in
                        let items = app.libraries(of: kind).flatMap(\.items)
                        if !items.isEmpty {
                            MultiplexShelf(kind.label, items: Array(items.prefix(16))) { item in
                                ItemTile(item: item, shape: ItemTile.shape(for: kind)) {
                                    open(item)
                                }
                            }
                        }
                    }
                }
            }
            .refreshable { await app.refresh() }
            .navigationTitle("Home")
            .navigationDestination(for: MediaItem.self) { item in
                DetailView(item: item, reveal: { open($0) })
            }
            .navigationDestination(for: HomeSubRoute.self) { route in
                switch route {
                case .liveTV:
                    LiveTVView(embedded: true)
                case .music:
                    BrowseView(kind: .music, embedded: true, onReveal: { open($0) })
                case .photos:
                    PhotosView(embedded: true, onOpenAlbum: { open($0) })
                case .downloads:
                    DownloadsView(embedded: true)
                }
            }
            #if os(iOS)
            .scrollEdgeEffectStyle(.soft, for: .top)
            .toolbarTitleDisplayMode(.inlineLarge)
            .toolbar {
                ToolbarItem(placement: .topBarLeading) {
                    MultiplexLogo(size: theme.size(.title))
                        .foregroundStyle(theme.palette.textPrimary.color)
                }
                ToolbarItem(placement: .topBarTrailing) {
                    ServerSwitcherMenu()
                }
            }
            #endif
        }
        .fullScreenCover(item: $lightbox) { photo in
            PhotoLightboxView(photo: photo) { lightbox = nil }
                .environment(app)
                .environment(\.multiplexTheme, theme)
        }
    }

    private var quickMediaKinds: [MediaKind] {
        [.movies, .tv, .music, .photos]
    }

    private var featuredItem: MediaItem? {
        if let resuming = app.continueWatching.first(where: { $0.art != nil }) ?? app.continueWatching.first {
            return resuming
        }
        let movies = app.libraries(of: .movies).flatMap(\.items)
        if let movie = movies.first(where: { $0.art != nil }) ?? movies.first {
            return movie
        }
        let shows = app.libraries(of: .tv).flatMap(\.items)
        return shows.first(where: { $0.art != nil }) ?? shows.first
    }

    private var quickAccessBar: some View {
        ScrollView(.horizontal) {
            HStack(spacing: theme.gap / 2) {
                quickPill(title: MediaKind.liveTV.label, systemImage: MediaKind.liveTV.systemImage, route: .liveTV)
                quickPill(title: MediaKind.music.label, systemImage: MediaKind.music.systemImage, route: .music)
                quickPill(title: MediaKind.photos.label, systemImage: MediaKind.photos.systemImage, route: .photos)
                quickPill(
                    title: app.downloads.entries.isEmpty ? "Downloads" : "Downloads (\(app.downloads.entries.count))",
                    systemImage: "arrow.down.circle",
                    route: .downloads
                )
            }
            .padding(.horizontal, theme.edgeInset)
            .padding(.vertical, theme.gap / 4)
        }
        .scrollIndicators(.hidden)
    }

    private func quickPill(title: String, systemImage: String, route: HomeSubRoute) -> some View {
        Button {
            path.append(route)
        } label: {
            Label(title, systemImage: systemImage)
                .font(theme.font(.caption))
                .foregroundStyle(theme.palette.textPrimary.color)
                .padding(.horizontal, theme.gap)
                .padding(.vertical, theme.gap / 2)
                .multiplexGlass(in: Capsule(), interactive: true)
        }
        .buttonStyle(.plain)
    }

    private func open(_ item: MediaItem) {
        switch item.playable {
        case .image:
            lightbox = item
        case .audio, .live:
            app.play(item)
        case .video, nil:
            path.append(item)
        }
    }
}

/// Offline downloads list with progress, cancellation, retry, deletion, and direct offline playback.
public struct DownloadsView: View {
    let embedded: Bool
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    public init(embedded: Bool = false) {
        self.embedded = embedded
    }

    public var body: some View {
        if embedded {
            content
        } else {
            NavigationStack {
                content
            }
        }
    }

    private var content: some View {
        Group {
            if app.downloads.entries.isEmpty {
                VStack(spacing: theme.gap / 2) {
                    Image(systemName: "arrow.down.circle")
                        .font(theme.font(.display))
                        .foregroundStyle(theme.palette.textTertiary.color)
                    Text("No Offline Downloads")
                        .font(theme.font(.title))
                    Text("Download movies or episodes from their details page to watch without a connection.")
                        .font(theme.font(.body))
                        .foregroundStyle(theme.palette.textSecondary.color)
                        .multilineTextAlignment(.center)
                }
                .padding(theme.edgeInset)
            } else {
                List {
                    ForEach(app.downloads.entries) { entry in
                        downloadRow(entry)
                    }
                }
            }
        }
        .navigationTitle("Downloads")
    }

    private func downloadRow(_ entry: DownloadEntry) -> some View {
        HStack(spacing: theme.gap) {
            VStack(alignment: .leading, spacing: theme.gap / 4) {
                Text(entry.item.title)
                    .font(theme.font(.body))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .lineLimit(1)
                statusLabel(for: entry.status)
            }
            Spacer(minLength: 0)
            switch entry.status {
            case .downloading:
                Button("Cancel", systemImage: "xmark.circle") {
                    app.downloads.cancelDownload(ratingKey: entry.id)
                }
                .labelStyle(.iconOnly)
                .buttonStyle(.plain)
            case .completed:
                Button("Play", systemImage: "play.fill") {
                    app.play(entry.item)
                }
                .multiplexGlassButton(prominent: true)
                Button("Delete", systemImage: "trash", role: .destructive) {
                    app.downloads.deleteDownload(ratingKey: entry.id)
                }
                .labelStyle(.iconOnly)
                .buttonStyle(.plain)
            case .failed:
                if let server = app.server {
                    Button("Retry", systemImage: "arrow.clockwise") {
                        app.downloads.startDownload(entry.item, server: server)
                    }
                    .labelStyle(.iconOnly)
                    .buttonStyle(.plain)
                }
                Button("Delete", systemImage: "trash", role: .destructive) {
                    app.downloads.deleteDownload(ratingKey: entry.id)
                }
                .labelStyle(.iconOnly)
                .buttonStyle(.plain)
            }
        }
    }

    @ViewBuilder
    private func statusLabel(for status: DownloadStatus) -> some View {
        switch status {
        case let .downloading(progress):
            VStack(alignment: .leading, spacing: theme.gap / 4) {
                ProgressView(value: progress)
                Text("Downloading \(Int((progress * 100).rounded()))%")
                    .font(theme.font(.caption).monospacedDigit())
                    .foregroundStyle(theme.palette.textSecondary.color)
            }
        case let .completed(_, byteCount):
            Text("Ready offline · \(ByteCountFormatter.string(fromByteCount: byteCount, countStyle: .file))")
                .font(theme.font(.caption))
                .foregroundStyle(theme.palette.syncActive.color)
        case let .failed(message):
            Text(message)
                .font(theme.font(.caption))
                .foregroundStyle(theme.palette.warning.color)
                .lineLimit(2)
        }
    }
}

/// Reusable download action button for movie details and episode rows.
struct DownloadActionButton: View {
    let item: MediaItem
    let iconOnly: Bool
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    init(item: MediaItem, iconOnly: Bool = false) {
        self.item = item
        self.iconOnly = iconOnly
    }

    var body: some View {
        if let entry = app.downloads.entry(for: item.ratingKey) {
            switch entry.status {
            case let .downloading(progress):
                Button {
                    app.downloads.cancelDownload(ratingKey: item.ratingKey)
                } label: {
                    if iconOnly {
                        Label("Cancel download", systemImage: "stop.circle")
                            .labelStyle(.iconOnly)
                    } else {
                        Label("\(Int((progress * 100).rounded()))%", systemImage: "stop.circle")
                    }
                }
                .multiplexGlassButton()
            case .completed:
                Menu {
                    Button("Play Offline", systemImage: "play.fill") {
                        app.play(item)
                    }
                    Button("Remove Download", systemImage: "trash", role: .destructive) {
                        app.downloads.deleteDownload(ratingKey: item.ratingKey)
                    }
                } label: {
                    if iconOnly {
                        Label("Downloaded", systemImage: "checkmark.circle.fill")
                            .labelStyle(.iconOnly)
                    } else {
                        Label("Downloaded", systemImage: "checkmark.circle.fill")
                    }
                }
                .multiplexGlassButton()
            case .failed:
                Button {
                    if let server = app.server {
                        app.downloads.startDownload(item, server: server)
                    }
                } label: {
                    if iconOnly {
                        Label("Retry download", systemImage: "arrow.clockwise.circle")
                            .labelStyle(.iconOnly)
                    } else {
                        Label("Retry Download", systemImage: "arrow.clockwise.circle")
                    }
                }
                .multiplexGlassButton()
            }
        } else if item.firstPart != nil, item.playable == .video || item.playable == .audio, let server = app.server {
            Button {
                app.downloads.startDownload(item, server: server)
            } label: {
                if iconOnly {
                    Label("Download", systemImage: "arrow.down.circle")
                        .labelStyle(.iconOnly)
                } else {
                    Label("Download", systemImage: "arrow.down.circle")
                }
            }
            .multiplexGlassButton()
        }
    }
}
#endif
