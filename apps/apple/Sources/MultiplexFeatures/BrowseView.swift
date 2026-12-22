#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Hero plus shelves for Movies, TV Shows or Music, with Continue Watching and drill-in details.
public struct BrowseView: View {
    let kind: MediaKind
    let embedded: Bool
    let onReveal: ((MediaItem) -> Void)?
    @State private var path: [MediaItem] = []
    @State private var inviteItem: MediaItem?
    @State private var lightbox: MediaItem?
    #if os(iOS)
    @State private var isHeaderElevated = false
    #endif
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var horizontalSizeClass
    #endif

    public init(kind: MediaKind, embedded: Bool = false, onReveal: ((MediaItem) -> Void)? = nil) {
        self.kind = kind
        self.embedded = embedded
        self.onReveal = onReveal
    }

    public var body: some View {
        Group {
            if embedded {
                browseContent
            } else {
                NavigationStack(path: $path) {
                    browseContent
                }
            }
        }
        .multiplexSheet(isPresented: Binding(get: { inviteItem != nil }, set: { if !$0 { inviteItem = nil } })) {
            if let item = inviteItem {
                WatchTogetherInviteSheet(item: item, dismiss: { inviteItem = nil })
                    .environment(app)
            }
        }
        .fullScreenCover(item: $lightbox) { photo in
            PhotoLightboxView(photo: photo) { lightbox = nil }
                .environment(app)
                .environment(\.multiplexTheme, theme)
        }
    }

    private var browseContent: some View {
        let libraries = app.libraries(of: kind)
        let all = libraries.flatMap(\.items)
        let featured = all.first(where: { $0.art != nil }) ?? all.first
        #if os(iOS)
        let isCompact = horizontalSizeClass == .compact
        let elevationThreshold: CGFloat = featured != nil
            ? max(theme.gap, theme.heroHeight(isCompact: isCompact) * 0.62)
            : theme.gap * 0.5
        #endif

        return ZStack(alignment: .top) {
            ScrollView {
                LazyVStack(alignment: .leading, spacing: theme.gap) {
                    if let featured {
                        FeaturedHero(item: featured, bleedTop: !embedded, reveal: { reveal($0) })
                    } else if !embedded {
                        #if os(iOS)
                        Color.clear
                            .frame(height: theme.topSafeAreaInset + theme.size(.display) + theme.gap)
                        #endif
                    }
                    let resume = continueWatchingItems(fallbackFrom: all, excluding: featured)
                    if !resume.isEmpty {
                        MultiplexShelf("Continue Watching", items: resume) { item in
                            ItemTile(item: item, shape: .still) {
                                if item.playable != nil {
                                    app.play(item)
                                } else {
                                    reveal(item)
                                }
                            }
                            .mediaItemMenu(
                                item,
                                details: { reveal(item) },
                                invite: { inviteItem = item },
                                inContinueWatching: true
                            )
                        }
                    }
                    ForEach(libraries) { library in
                        shelf(library.section.title, library.items)
                    }
                    if libraries.isEmpty {
                        Text("No \(kind.label) libraries on \(app.server?.name ?? "this server").")
                            .font(theme.font(.body))
                            .foregroundStyle(theme.palette.textSecondary.color)
                            .padding(theme.edgeInset)
                    }
                }
            }
            .ignoresSafeArea(edges: embedded ? Edge.Set() : .top)
            .refreshable { await app.refresh() }
            #if os(iOS)
            .onScrollGeometryChange(for: Bool.self) { geometry in
                guard !embedded else { return false }
                return (geometry.contentOffset.y + geometry.contentInsets.top) > elevationThreshold
            } action: { _, elevated in
                if !embedded {
                    isHeaderElevated = elevated
                }
            }
            #endif

            #if os(iOS)
            if !embedded {
                FloatingHeroHeader(title: kind.label, elevated: isHeaderElevated)
            }
            #endif
        }
        .navigationDestination(for: MediaItem.self) { item in DetailView(item: item, reveal: { reveal($0) }) }
        .navigationTitle(kind.label)
        #if os(iOS)
        .modifier(BrowseNavigationChrome(embedded: embedded))
        #endif
    }

    private func continueWatchingItems(fallbackFrom all: [MediaItem], excluding featured: MediaItem?) -> [MediaItem] {
        let base: [MediaItem] = switch kind {
        case .movies:
            app.continueWatching.filter { $0.type == "movie" }.isEmpty
                ? all.filter { ($0.viewOffset ?? 0) > 0 }
                : app.continueWatching.filter { $0.type == "movie" }
        case .tv:
            app.continueWatching.filter { $0.type == "episode" || $0.type == "show" }.isEmpty
                ? all.filter { ($0.viewOffset ?? 0) > 0 }
                : app.continueWatching.filter { $0.type == "episode" || $0.type == "show" }
        case .music, .liveTV, .photos:
            []
        }
        guard let featured else { return base }
        let deduped = base.filter { $0.ratingKey != featured.ratingKey }
        return deduped.isEmpty ? base : deduped
    }

    private func reveal(_ item: MediaItem) {
        if let onReveal {
            onReveal(item)
        } else if item.playable == .image {
            lightbox = item
        } else {
            path.append(item)
        }
    }

    private func shelf(_ title: String, _ items: [MediaItem]) -> some View {
        MultiplexShelf(title, items: items) { item in
            ItemTile(item: item, shape: ItemTile.shape(for: kind)) { reveal(item) }
                .mediaItemMenu(item, details: { reveal(item) }, invite: { inviteItem = item })
        }
    }
}

#if os(iOS)
private struct BrowseNavigationChrome: ViewModifier {
    let embedded: Bool

    func body(content: Content) -> some View {
        if embedded {
            content
                .scrollEdgeEffectStyle(.soft, for: .top)
                .toolbar {
                    ToolbarItem(placement: .topBarTrailing) {
                        ServerSwitcherMenu()
                    }
                }
        } else {
            content.toolbar(.hidden, for: .navigationBar)
        }
    }
}
#endif

struct FeaturedHero: View {
    let item: MediaItem
    let bleedTop: Bool
    let summaryWhenCompact: Bool
    let titleLineLimit: Int
    /// Opens a container item; `nil` when the hero already shows that item's detail page.
    let reveal: ((MediaItem) -> Void)?
    @State private var containerWidth: CGFloat = 0
    @State private var inviteSheetVisible = false
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var horizontalSizeClass
    #endif

    init(
        item: MediaItem,
        bleedTop: Bool = false,
        summaryWhenCompact: Bool = true,
        titleLineLimit: Int = 2,
        reveal: ((MediaItem) -> Void)?
    ) {
        self.item = item
        self.bleedTop = bleedTop
        self.summaryWhenCompact = summaryWhenCompact
        self.titleLineLimit = titleLineLimit
        self.reveal = reveal
    }

    var body: some View {
        let isCompact: Bool = {
            #if os(iOS)
            return horizontalSizeClass == .compact
            #else
            return false
            #endif
        }()
        let heroHeight = theme.heroHeight(isCompact: isCompact) + (bleedTop ? theme.topSafeAreaInset : 0)
        let aspect = MultiplexTokens.Primitive.heroBackdrop
        let effectiveWidth = containerWidth > 0 ? containerWidth : heroHeight * CGFloat(aspect.ratio)
        let pixelWidth = Int((effectiveWidth * displayScale).rounded())
        let pixelHeight = Int((heroHeight * displayScale).rounded())
        // Episodes headline their show (show art) over `S1 · E1 · Episode · 45m left`,
        // matching Web and Desktop; movies headline the title over `Year · Runtime`.
        let backdropPath = item.type == "episode"
            ? (item.grandparentArt ?? item.art ?? item.thumb)
            : (item.art ?? item.grandparentArt ?? item.thumb)
        MultiplexHero(
            title: item.heroHeadline,
            metadata: item.heroEyebrow,
            summary: item.summary,
            backdrop: app.artwork(backdropPath, pixelWidth: pixelWidth, pixelHeight: pixelHeight),
            bleedTop: bleedTop,
            summaryWhenCompact: summaryWhenCompact,
            titleLineLimit: titleLineLimit
        ) {
            if item.playable != nil {
                Button((item.viewOffset ?? 0) > 0 ? "Resume" : "Play", systemImage: "play.fill") {
                    app.play(item)
                }
                .multiplexGlassButton(prominent: true)
                if item.playable == .video {
                    Button(WatchTogetherCopy.title, systemImage: "person.2.fill") {
                        inviteSheetVisible = true
                    }
                    .multiplexGlassButton()
                }
            }
            if item.playable == nil, let reveal {
                Button("Open", systemImage: "chevron.right") { reveal(item) }
                    .multiplexGlassButton()
            }
            // The hero stands in for its item's tile, so it carries the tile's menu too.
            if item.tracksWatchedState, let reveal {
                Menu {
                    MediaItemActions(
                        app: app,
                        item: item,
                        details: { reveal(item) },
                        invite: { inviteSheetVisible = true },
                        inContinueWatching: app.continueWatching.contains { $0.ratingKey == item.ratingKey }
                    )
                } label: {
                    Label("More", systemImage: "ellipsis")
                        .labelStyle(.iconOnly)
                }
                .multiplexGlassButton(shape: .circle)
            }
        }
        .onGeometryChange(for: CGFloat.self) { proxy in
            proxy.size.width
        } action: { newWidth in
            if newWidth > 0 { containerWidth = newWidth }
        }
        .multiplexSheet(isPresented: $inviteSheetVisible) {
            WatchTogetherInviteSheet(item: item, dismiss: { inviteSheetVisible = false })
                .environment(app)
        }
    }
}

/// Page chrome for a detail screen: the hero's artwork runs behind the status and navigation bars
/// on the app canvas. The title stays set for the back button and history, but only the hero shows it.
struct DetailPageChrome: ViewModifier {
    /// Detail heroes show long titles whole.
    static let titleLineLimit = 4

    let title: String
    @Environment(\.multiplexTheme) private var theme

    func body(content: Content) -> some View {
        content
            .ignoresSafeArea(edges: .top)
            .background(theme.palette.canvas.color.ignoresSafeArea())
            .navigationTitle(title)
            #if os(iOS)
            .navigationBarTitleDisplayMode(.inline)
            .toolbar(removing: .title)
            #endif
    }
}

/// Item detail: shows use `ShowDetailView` (season picker + vertical episode list);
/// artists and albums drill into tracks; movies/episodes expose watched state, downloads & metadata.
struct DetailView: View {
    let item: MediaItem
    let reveal: (MediaItem) -> Void
    @State private var detailedItem: MediaItem?
    @State private var children: [MediaItem] = []
    @State private var isClearingResume = false
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    private var activeItem: MediaItem { detailedItem ?? item }

    var body: some View {
        if item.type == "show" {
            ShowDetailView(show: item)
        } else {
            ScrollView {
                LazyVStack(alignment: .leading, spacing: theme.gap) {
                    // Already on this item's page: no "Open" that would push it again.
                    FeaturedHero(
                        item: activeItem,
                        bleedTop: true,
                        titleLineLimit: DetailPageChrome.titleLineLimit,
                        reveal: nil
                    )
                    if activeItem.playable == .video {
                        if activeItem.isWatched { watchedBadge }
                        secondaryActions
                    }
                    if children.contains(where: { $0.type == "track" }) {
                        TrackList(tracks: children)
                    } else if !children.isEmpty {
                        MultiplexShelf(childTitle, items: children) { child in
                            if child.playable == .image {
                                // Photos open in the lightbox the hosting screen owns, never the player.
                                ItemTile(item: child, shape: .photo) { reveal(child) }
                            } else if child.playable != nil {
                                ItemTile(item: child, shape: child.type == "episode" ? .still : .poster) {
                                    app.play(child, episodeQueue: child.type == "episode" ? children : [])
                                }
                            } else {
                                ItemTile(item: child, shape: child.type == "album" ? .album : .poster) { reveal(child) }
                            }
                        }
                    }
                }
            }
            .modifier(DetailPageChrome(title: activeItem.title))
            .task(id: item.ratingKey) {
                if item.playable == .video {
                    detailedItem = await app.metadata(for: item.ratingKey)
                } else {
                    children = await app.children(of: item)
                }
            }
        }
    }

    /// Year and runtime are already in the hero, so only the watched state is worth a line here.
    private var watchedBadge: some View {
        Label("Watched", systemImage: "checkmark.circle.fill")
            .font(theme.font(.caption))
            .foregroundStyle(theme.palette.textSecondary.color)
            .padding(.horizontal, theme.edgeInset)
    }

    /// Download, Watchlist, watched state, playlist and Continue Watching actions, most used and
    /// shortest first, scrolling sideways when they do not fit.
    private var secondaryActions: some View {
        ScrollView(.horizontal) {
            HStack(spacing: theme.gap / 2) {
                DownloadActionButton(item: activeItem)
                WatchlistToggleButton(item: activeItem)
                WatchedStateButtons(item: activeItem) { watched in
                    Task { await updateWatched(watched) }
                }
                .multiplexGlassButton()
                PlaylistMenu(item: activeItem)
                if (activeItem.viewOffset ?? 0) > 0 {
                    Button("Remove from Continue Watching", systemImage: "xmark.circle") {
                        Task { await clearResumePoint() }
                    }
                    .multiplexGlassButton()
                    .disabled(isClearingResume)
                }
            }
            .font(theme.font(.caption))
            .padding(.vertical, theme.gap / 4)
        }
        .scrollIndicators(.hidden)
        .scrollClipDisabled()
        .contentMargins(.horizontal, theme.edgeInset, for: .scrollContent)
        #if os(tvOS)
        .focusSection()
        #endif
    }

    private func updateWatched(_ watched: Bool) async {
        let original = activeItem
        detailedItem = original.markingWatched(watched)
        guard await app.setWatched(watched, for: original) else {
            detailedItem = original
            return
        }
        if let refreshed = await app.metadata(for: activeItem.ratingKey) {
            detailedItem = refreshed
        }
    }

    private func clearResumePoint() async {
        isClearingResume = true
        defer { isClearingResume = false }
        guard await app.removeFromContinueWatching(activeItem) else { return }
        detailedItem = activeItem.clearingResumePoint()
        if let refreshed = await app.metadata(for: activeItem.ratingKey) {
            detailedItem = refreshed
        }
    }

    private var childTitle: String {
        switch item.type {
        case "show": "Seasons"
        case "season": "Episodes"
        case "artist": "Albums"
        default: "More"
        }
    }
}

struct TrackList: View {
    let tracks: [MediaItem]
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        VStack(alignment: .leading, spacing: theme.gap / 2) {
            ForEach(tracks) { track in
                Button {
                    app.play(track, queue: tracks)
                } label: {
                    HStack(spacing: theme.gap) {
                        Text(track.index.map(String.init) ?? "·")
                            .font(theme.font(.caption).monospacedDigit())
                            .foregroundStyle(theme.palette.textTertiary.color)
                        Text(track.title).font(theme.font(.body)).lineLimit(1)
                        Spacer()
                        if app.player.current?.ratingKey == track.ratingKey {
                            Image(systemName: "speaker.wave.2.fill").foregroundStyle(theme.palette.accent.color)
                        }
                    }
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
            }
        }
        .padding(.horizontal, theme.edgeInset)
    }
}
#endif
