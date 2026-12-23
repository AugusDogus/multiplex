#if os(tvOS)
import Foundation
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Apple TV Home: a full-bleed featured hero behind the tab bar, then curated shelves (open Watch
/// Together rooms, Continue Watching, Watchlist, Live TV On Now, Downloaded, and one per media
/// kind) whose headers open the full library.
public struct TVHomeView: View {
    @State private var path = NavigationPath()
    @State private var lightbox: MediaItem?
    @State private var inviteItem: MediaItem?
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.scenePhase) private var scenePhase

    public init() {}

    public var body: some View {
        let featured = featuredItem
        let serverName = app.server?.name

        NavigationStack(path: $path) {
            ZStack(alignment: .top) {
                ScrollView {
                    LazyVStack(alignment: .leading, spacing: theme.gap) {
                        if let featured {
                            FeaturedHero(item: featured, bleedTop: true, reveal: { open($0) })
                        } else {
                            // Clears the top tab bar.
                            Color.clear
                                .frame(height: theme.topSafeAreaInset + theme.size(.display) + theme.gap)
                        }

                        if !app.room.rooms.isEmpty {
                            MultiplexShelf(WatchTogetherCopy.title, items: app.room.rooms) { room in
                                WatchTogetherRoomTile(room: room, shape: .still) { openRoom(room) }
                            }
                        }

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
                                onSeeAll: { path.append(TVLibraryDestination.liveTV) }
                            ) { airing in
                                ItemTile(item: airing.item, shape: .channel) {
                                    Task { await app.watch(airing) }
                                }
                            }
                        }

                        let downloaded = app.downloads.completedEntries(forServer: app.server?.machineIdentifier)
                        if !downloaded.isEmpty {
                            MultiplexShelf(
                                "Downloaded",
                                items: downloaded,
                                onSeeAll: { path.append(TVLibraryDestination.downloads) }
                            ) { entry in
                                ItemTile(item: entry.item, shape: entry.item.type == "episode" ? .still : .poster) {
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
                                    onSeeAll: { path.append(TVLibraryDestination(kind: kind)) }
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
            }
            // Pure canvas behind every shelf so the hero's bottom fade lands on the exact page
            // color instead of the navigation container's system background (no seam).
            .background(theme.palette.canvas.color.ignoresSafeArea())
            .navigationTitle("Home")
            .navigationDestination(for: MediaItem.self) { item in
                TVDetailView(item: item, reveal: { open($0) })
            }
            .navigationDestination(for: TVLibraryDestination.self) { destination in
                TVLibraryDestinationView(destination: destination, reveal: { open($0) })
                    .navigationTitle(destination.title)
            }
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

    /// Home shelves surface fresh additions first; the full grid behind each is sortable.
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

    var body: some View {
        let tileWidth = MultiplexTile.width(for: shape, theme: theme)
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
#endif
