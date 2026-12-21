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

private struct HorizontalScrollEdges: Equatable, Sendable {
    var leading = false
    var trailing = false
}

/// Home tab: Continue Watching, sharp Retina full-bleed featured hero behind status bar and
/// floating header, 1-tap access to Live TV, Music, Photos, and Offline Downloads, plus quick
/// shelves across every media kind.
public struct HomeView: View {
    @State private var path = NavigationPath()
    @State private var lightbox: MediaItem?
    #if os(iOS)
    @State private var isHeaderElevated = false
    #endif
    @State private var quickStripEdges = HorizontalScrollEdges()
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var horizontalSizeClass
    #endif

    public init() {}

    public var body: some View {
        let featured = featuredItem
        #if os(iOS)
        let isCompact = horizontalSizeClass == .compact
        let elevationThreshold: CGFloat = featured != nil
            ? max(theme.gap, theme.heroHeight(isCompact: isCompact) * 0.62)
            : theme.gap * 0.5
        #endif

        NavigationStack(path: $path) {
            ZStack(alignment: .top) {
                ScrollView {
                    LazyVStack(alignment: .leading, spacing: theme.gap) {
                        if let featured {
                            FeaturedHero(item: featured, bleedTop: true, reveal: { open($0) })
                        } else {
                            #if os(iOS)
                            Color.clear
                                .frame(height: theme.topSafeAreaInset + theme.size(.display) + theme.gap)
                            #endif
                        }

                        quickAccessBar

                        let resumeItems = continueWatchingShelfItems(excluding: featured)
                        if !resumeItems.isEmpty {
                            MultiplexShelf("Continue Watching", items: resumeItems) { item in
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

                        let downloaded = app.downloads.completedEntries(forServer: app.server?.machineIdentifier)
                        if !downloaded.isEmpty {
                            MultiplexShelf("Downloaded", items: downloaded) { entry in
                                ItemTile(item: entry.item, shape: entry.item.type == "episode" ? .still : .poster) {
                                    app.playDownloaded(entry)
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
                .ignoresSafeArea(edges: .top)
                .refreshable { await app.refresh() }
                #if os(iOS)
                .onScrollGeometryChange(for: Bool.self) { geometry in
                    (geometry.contentOffset.y + geometry.contentInsets.top) > elevationThreshold
                } action: { _, elevated in
                    isHeaderElevated = elevated
                }
                #endif

                #if os(iOS)
                FloatingHeroHeader(title: "Home", elevated: isHeaderElevated)
                #endif
            }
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
            .toolbar(.hidden, for: .navigationBar)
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
        let movies = app.libraries(of: .movies).flatMap(\.items)
        let shows = app.libraries(of: .tv).flatMap(\.items)
        if app.continueWatching.count == 1, let onlyResume = app.continueWatching.first {
            let distinctCandidates = (movies + shows).filter {
                $0.ratingKey != onlyResume.ratingKey && $0.ratingKey != onlyResume.grandparentRatingKey
            }
            if let distinct = distinctCandidates.first(where: { $0.art != nil }) ?? distinctCandidates.first {
                return distinct
            }
        }
        if let resuming = app.continueWatching.first(where: { $0.art != nil || $0.grandparentArt != nil }) ?? app.continueWatching.first {
            return resuming
        }
        if let movie = movies.first(where: { $0.art != nil }) ?? movies.first {
            return movie
        }
        return shows.first(where: { $0.art != nil }) ?? shows.first
    }

    private func continueWatchingShelfItems(excluding featured: MediaItem?) -> [MediaItem] {
        guard let featured else { return app.continueWatching }
        let filtered = app.continueWatching.filter { $0.ratingKey != featured.ratingKey }
        return filtered.isEmpty ? app.continueWatching : filtered
    }

    private var quickAccessBar: some View {
        let fadeWidth = theme.edgeInset * 1.25
        let scrollThreshold = CGFloat(theme.capabilities.minStrokePx) * 2
        return ScrollView(.horizontal) {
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
            .padding(.vertical, theme.gap / 4)
            .scrollTargetLayout()
        }
        .scrollIndicators(.hidden)
        .scrollTargetBehavior(.viewAligned)
        .contentMargins(.leading, theme.edgeInset, for: .scrollContent)
        .contentMargins(.trailing, theme.edgeInset * 1.5, for: .scrollContent)
        .onScrollGeometryChange(for: HorizontalScrollEdges.self) { geometry in
            let leadingOffset = geometry.contentOffset.x + geometry.contentInsets.leading
            let maxScrollX = max(
                0,
                geometry.contentSize.width
                    + geometry.contentInsets.leading
                    + geometry.contentInsets.trailing
                    - geometry.containerSize.width
            )
            return HorizontalScrollEdges(
                leading: leadingOffset > scrollThreshold,
                trailing: maxScrollX > scrollThreshold && leadingOffset < maxScrollX - scrollThreshold
            )
        } action: { _, edges in
            quickStripEdges = edges
        }
        .mask {
            let opaque = theme.palette.canvas.color
            let clear = theme.palette.canvas.color.opacity(0)
            HStack(spacing: 0) {
                if quickStripEdges.leading {
                    LinearGradient(
                        colors: [clear, opaque],
                        startPoint: .leading,
                        endPoint: .trailing
                    )
                    .frame(width: fadeWidth)
                }
                Rectangle().fill(opaque)
                if quickStripEdges.trailing {
                    LinearGradient(
                        colors: [opaque, clear],
                        startPoint: .leading,
                        endPoint: .trailing
                    )
                    .frame(width: fadeWidth)
                }
            }
        }
        .animation(
            reduceMotion ? MultiplexMotion.reducedMotionFade() : MultiplexMotion.press,
            value: quickStripEdges
        )
    }

    private func quickPill(title: String, systemImage: String, route: HomeSubRoute) -> some View {
        Button {
            path.append(route)
        } label: {
            Label(title, systemImage: systemImage)
                .font(theme.font(.caption).weight(.medium))
                .foregroundStyle(theme.palette.textPrimary.color)
                .fixedSize(horizontal: true, vertical: false)
                .padding(.horizontal, theme.gap * 0.85)
                .padding(.vertical, theme.gap * 0.45)
                .multiplexGlass(in: Capsule(), interactive: true)
        }
        .multiplexPressStyle()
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
    let offlineMode: Bool
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    public init(embedded: Bool = false, offlineMode: Bool = false) {
        self.embedded = embedded
        self.offlineMode = offlineMode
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

    private var visibleEntries: [DownloadEntry] {
        offlineMode ? app.downloads.completedEntries : app.downloads.entries
    }

    private var content: some View {
        Group {
            if visibleEntries.isEmpty {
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
                    if offlineMode {
                        Section {
                            Label("Offline mode. Resume progress syncs automatically when you reconnect.", systemImage: "wifi.slash")
                                .font(theme.font(.caption))
                                .foregroundStyle(theme.palette.textSecondary.color)
                        }
                    }
                    ForEach(visibleEntries) { entry in
                        downloadRow(entry)
                    }
                }
            }
        }
        .navigationTitle(offlineMode ? "Offline Downloads" : "Downloads")
    }

    private func downloadRow(_ entry: DownloadEntry) -> some View {
        HStack(spacing: theme.gap) {
            VStack(alignment: .leading, spacing: theme.gap / 4) {
                Text(entry.item.title)
                    .font(theme.font(.body))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .lineLimit(1)
                if let subtitle = rowSubtitle(for: entry) {
                    Text(subtitle)
                        .font(theme.font(.caption))
                        .foregroundStyle(theme.palette.textSecondary.color)
                        .lineLimit(1)
                }
                statusLabel(for: entry)
            }
            Spacer(minLength: 0)
            switch entry.status {
            case .downloading:
                Button("Cancel", systemImage: "xmark.circle") {
                    app.downloads.cancelDownload(key: entry.key)
                }
                .labelStyle(.iconOnly)
                .buttonStyle(.plain)
            case .completed:
                Button("Play", systemImage: "play.fill") {
                    app.playDownloaded(entry)
                }
                .multiplexGlassButton(prominent: true)
                Button("Delete", systemImage: "trash", role: .destructive) {
                    app.downloads.deleteDownload(key: entry.key)
                }
                .labelStyle(.iconOnly)
                .buttonStyle(.plain)
            case .failed:
                if let server = app.server, server.machineIdentifier == entry.key.serverMachineIdentifier {
                    Button("Retry", systemImage: "arrow.clockwise") {
                        app.downloads.startDownload(entry.item, server: server)
                    }
                    .labelStyle(.iconOnly)
                    .buttonStyle(.plain)
                }
                Button("Delete", systemImage: "trash", role: .destructive) {
                    app.downloads.deleteDownload(key: entry.key)
                }
                .labelStyle(.iconOnly)
                .buttonStyle(.plain)
            }
        }
    }

    private func rowSubtitle(for entry: DownloadEntry) -> String? {
        var parts: [String] = []
        if let meta = entry.item.heroMetadataLine {
            parts.append(meta)
        }
        if let serverName = entry.serverName, !serverName.isEmpty {
            parts.append(serverName)
        }
        return parts.isEmpty ? nil : parts.joined(separator: " · ")
    }

    @ViewBuilder
    private func statusLabel(for entry: DownloadEntry) -> some View {
        switch entry.status {
        case let .downloading(progress):
            VStack(alignment: .leading, spacing: theme.gap / 4) {
                ProgressView(value: progress)
                Text("Downloading \(Int((progress * 100).rounded()))%")
                    .font(theme.font(.caption).monospacedDigit())
                    .foregroundStyle(theme.palette.textSecondary.color)
            }
        case let .completed(_, byteCount):
            let sizeText = ByteCountFormatter.string(fromByteCount: byteCount, countStyle: .file)
            if let offline = app.downloads.offlineProgress(for: entry.key), offline.durationMs > 0 {
                let pct = min(100, Int((Double(offline.positionMs) / Double(offline.durationMs) * 100).rounded()))
                Text(offline.shouldScrobble ? "Watched offline · \(sizeText)" : "Resume \(pct)% · \(sizeText)")
                    .font(theme.font(.caption).monospacedDigit())
                    .foregroundStyle(theme.palette.syncActive.color)
            } else {
                Text("Ready offline · \(sizeText)")
                    .font(theme.font(.caption))
                    .foregroundStyle(theme.palette.syncActive.color)
            }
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
        if let entry = app.downloads.entry(for: item.ratingKey, serverMachineIdentifier: app.server?.machineIdentifier) {
            switch entry.status {
            case let .downloading(progress):
                Button {
                    app.downloads.cancelDownload(key: entry.key)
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
                        app.playDownloaded(entry)
                    }
                    Button("Remove Download", systemImage: "trash", role: .destructive) {
                        app.downloads.deleteDownload(key: entry.key)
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
