#if os(iOS) || os(tvOS)
import Foundation
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Home tab: a restrained full-bleed featured hero behind the status bar and floating header,
/// then calm curated shelves (open Watch Together rooms, Continue Watching, Live TV On Now,
/// Downloaded, and one per media kind). Compact iPhones show crisp 2:3 posters three across; shelf
/// header chevrons drill into the full library section. Every library also lives in the Library
/// tab, never in a chip bar.
public struct HomeView: View {
    @State private var path = NavigationPath()
    @State private var lightbox: MediaItem?
    @State private var inviteItem: MediaItem?
    #if os(iOS)
    @State private var isHeaderElevated = false
    #endif
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.scenePhase) private var scenePhase
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var horizontalSizeClass
    #endif

    public init() {}

    public var body: some View {
        let featured = featuredItem
        let isCompact: Bool = {
            #if os(iOS)
            return horizontalSizeClass == .compact
            #else
            return false
            #endif
        }()
        let serverName = app.server?.name
        #if os(iOS)
        let elevationThreshold: CGFloat = featured != nil
            ? max(theme.gap, theme.heroHeight(isCompact: isCompact) * 0.62)
            : theme.gap * 0.5
        #endif

        NavigationStack(path: $path) {
            ZStack(alignment: .top) {
                ScrollView {
                    LazyVStack(alignment: .leading, spacing: theme.gap) {
                        if let featured {
                            FeaturedHero(item: featured, bleedTop: true, summaryWhenCompact: false, reveal: { open($0) })
                        } else {
                            // Clears the floating header (iOS) or the top tab bar (tvOS).
                            Color.clear
                                .frame(height: theme.topSafeAreaInset + theme.size(.display) + theme.gap)
                        }

                        if !app.room.rooms.isEmpty {
                            let roomShape: MultiplexTile.Shape = isCompact ? .poster : .still
                            MultiplexShelf(WatchTogetherCopy.title, items: app.room.rooms) { room in
                                WatchTogetherRoomTile(room: room, shape: roomShape) { openRoom(room) }
                            }
                        }

                        let resumeItems = continueWatchingShelfItems(excluding: featured)
                        if !resumeItems.isEmpty {
                            MultiplexShelf("Continue Watching", items: resumeItems) { item in
                                ItemTile(item: item, shape: isCompact ? .poster : .still) {
                                    if item.playable != nil {
                                        app.play(item)
                                    } else {
                                        open(item)
                                    }
                                }
                                .mediaItemMenu(
                                    item,
                                    details: { open(item) },
                                    invite: { inviteItem = item },
                                    inContinueWatching: true
                                )
                            }
                        }

                        // Discover loads beside Home and never holds it up; the shelf appears once it answers.
                        if !app.watchlist.isEmpty {
                            MultiplexShelf("Watchlist", items: app.watchlist) { entry in
                                WatchlistTile(entry: entry) { open($0) }
                            }
                        }

                        let onNowAirings = app.guide.filter(\.onAir)
                        if !onNowAirings.isEmpty {
                            MultiplexShelf(
                                "Live TV On Now",
                                subtitle: serverName,
                                items: Array(onNowAirings.prefix(12)),
                                onSeeAll: { path.append(LibraryDestination.liveTV) }
                            ) { airing in
                                ItemTile(item: airing.item, shape: .channel) {
                                    app.play(airing.item)
                                }
                            }
                        }

                        let downloaded = app.downloads.completedEntries(forServer: app.server?.machineIdentifier)
                        if !downloaded.isEmpty {
                            MultiplexShelf(
                                "Downloaded",
                                items: downloaded,
                                onSeeAll: { path.append(LibraryDestination.downloads) }
                            ) { entry in
                                ItemTile(item: entry.item, shape: entry.item.type == "episode" && !isCompact ? .still : .poster) {
                                    app.playDownloaded(entry)
                                }
                            }
                        }

                        ForEach(quickMediaKinds, id: \.self) { kind in
                            let items = recentlyAdded(kind)
                            if !items.isEmpty {
                                MultiplexShelf(
                                    kind.label,
                                    subtitle: serverName,
                                    items: Array(items.prefix(16)),
                                    onSeeAll: { path.append(LibraryDestination(kind: kind)) }
                                ) { item in
                                    ItemTile(item: item, shape: ItemTile.shape(for: kind)) {
                                        open(item)
                                    }
                                    .mediaItemMenu(item, details: { open(item) }, invite: { inviteItem = item })
                                }
                            }
                        }
                    }
                    .padding(.bottom, theme.gap)
                }
                .ignoresSafeArea(edges: .top)
                .refreshable { await app.refresh() }
                .task(id: app.session?.user.uuid) {
                    await app.room.refreshRooms()
                }
                .onChange(of: scenePhase) { _, phase in
                    // Friends open rooms while the app is away, and Apple TV has no pull to refresh.
                    if phase == .active { Task { await app.room.refreshRooms() } }
                }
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
            #if os(iOS)
            .multiplexTabBarEdgeProtection()
            #endif
            // Pure canvas behind every shelf so the hero's bottom fade lands on the exact page
            // color instead of the navigation container's system background (no seam).
            .background(theme.palette.canvas.color.ignoresSafeArea())
            .navigationTitle("Home")
            .navigationDestination(for: MediaItem.self) { item in
                DetailView(item: item, reveal: { open($0) })
            }
            .navigationDestination(for: LibraryDestination.self) { destination in
                LibraryDestinationContent(destination: destination, reveal: { open($0) })
                    .navigationTitle(destination.title)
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
        .multiplexSheet(isPresented: Binding(get: { inviteItem != nil }, set: { if !$0 { inviteItem = nil } })) {
            if let item = inviteItem {
                WatchTogetherInviteSheet(item: item, dismiss: { inviteItem = nil })
                    .environment(app)
            }
        }
    }

    /// Joining opens the player with the room's lobby; the room already joined reopens its player.
    /// Taps while a join is running are ignored rather than disabling the tiles, which would throw
    /// focus off the shelf on Apple TV.
    private func openRoom(_ room: Room) {
        guard !app.room.isConnecting else { return }
        Task { await app.room.join(room.id) }
    }

    private var quickMediaKinds: [MediaKind] {
        [.movies, .tv, .music, .photos]
    }

    /// Home shelves surface fresh additions first, like Web, Desktop and Plex; the Library tab
    /// keeps the full sortable grid.
    private func recentlyAdded(_ kind: MediaKind) -> [MediaItem] {
        LibrarySort.recentlyAdded.sorted(app.libraries(of: kind).flatMap(\.items))
    }

    private var featuredItem: MediaItem? {
        let movies = recentlyAdded(.movies)
        let shows = recentlyAdded(.tv)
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

/// Watch Together room card for the Home shelf: what the room plays, who is in it, and a spinner
/// over the artwork while joining.
private struct WatchTogetherRoomTile: View {
    let room: Room
    let shape: MultiplexTile.Shape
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
        let tileWidth = MultiplexTile.width(for: shape, theme: theme, isCompact: isCompact)
        let media = app.room.media(for: room)
        let artworkPath = media.flatMap { ItemTile.artworkPath(for: $0.item, shape: shape) }
        MultiplexTile(
            title: room.title.isEmpty ? WatchTogetherCopy.title : room.title,
            subtitle: WatchTogetherCopy.participantsSummary(for: room.users),
            artwork: app.artwork(artworkPath, width: tileWidth * displayScale, aspect: shape.aspect, from: media?.server),
            shape: shape,
            badge: .together,
            activity: app.room.joiningRoomID == room.id ? WatchTogetherCopy.joining : nil,
            action: action
        )
        .accessibilityHint("Joins this Watch Together room")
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

    private var shape: MultiplexGlassButtonShape { iconOnly ? .circle : .capsule }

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
                .multiplexGlassButton(shape: shape)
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
                .multiplexGlassButton(shape: shape)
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
                .multiplexGlassButton(shape: shape)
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
            .multiplexGlassButton(shape: shape)
        }
    }
}
#endif
