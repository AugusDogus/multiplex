#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// One browsable section of the Library tab, also the target of Home shelf header chevrons.
/// The Library tab lists each server library on its own (`section`); Home drills into a kind.
enum LibraryDestination: Hashable, Sendable {
    case section(LibrarySection)
    case movies
    case tv
    case music
    case liveTV
    case photos
    case downloads

    init(kind: MediaKind) {
        switch kind {
        case .movies: self = .movies
        case .tv: self = .tv
        case .music: self = .music
        case .liveTV: self = .liveTV
        case .photos: self = .photos
        }
    }

    var mediaKind: MediaKind? {
        switch self {
        case let .section(section): MediaKind(sectionType: section.type)
        case .movies: .movies
        case .tv: .tv
        case .music: .music
        case .liveTV: .liveTV
        case .photos: .photos
        case .downloads: nil
        }
    }

    var title: String {
        if case let .section(section) = self { return section.title }
        return mediaKind?.label ?? "Downloads"
    }

    /// Library sections match by key, so a renamed library keeps its selection across reloads.
    func matches(_ other: LibraryDestination) -> Bool {
        switch (self, other) {
        case let (.section(lhs), .section(rhs)): lhs.key == rhs.key
        default: self == other
        }
    }
}

/// Library tab: a quiet text switcher over every server library by name (pinned libraries first,
/// in Plex pin order), then Live TV and Downloads, over a crisp poster grid, in the spirit of
/// Infuse and the Apple TV app. The active library can be pinned or unpinned in Plex.
public struct LibraryView: View {
    @State private var path = NavigationPath()
    @State private var selection: LibraryDestination?
    @State private var lightbox: MediaItem?
    @Namespace private var indicatorNamespace
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    public init() {}

    public var body: some View {
        let available = availableDestinations
        let current = resolvedDestination(in: available)
        NavigationStack(path: $path) {
            LibraryDestinationContent(destination: current, reveal: { open($0) }, browse: { path.append($0) })
                .id(current)
                .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
                #if os(iOS)
                .multiplexTabBarEdgeProtection()
                #endif
                .safeAreaInset(edge: .top, spacing: 0) {
                    header(available: available, current: current)
                }
                .background(theme.palette.canvas.color.ignoresSafeArea())
                .navigationTitle("Library")
                .navigationDestination(for: MediaItem.self) { item in
                    DetailView(item: item, reveal: { open($0) })
                }
                .navigationDestination(for: CuratedList.self) { list in
                    CuratedListView(list: list, reveal: { open($0) })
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

    /// Only sections with something in them: an empty library, Live TV without channels, and
    /// Downloads with nothing downloaded are all hidden alike.
    private var availableDestinations: [LibraryDestination] {
        var destinations = app.orderedLibraries
            .filter { !$0.items.isEmpty }
            .map { LibraryDestination.section($0.section) }
        if !app.channels.isEmpty { destinations.append(.liveTV) }
        if !app.downloads.entries.isEmpty { destinations.append(.downloads) }
        return destinations
    }

    private func resolvedDestination(in available: [LibraryDestination]) -> LibraryDestination {
        if let selection, let match = available.first(where: { $0.matches(selection) }) {
            return match
        }
        return available.first ?? .downloads
    }

    private func library(for destination: LibraryDestination) -> Library? {
        guard case let .section(section) = destination else { return nil }
        return app.libraries.first { $0.section.key == section.key }
    }

    private func header(available: [LibraryDestination], current: LibraryDestination) -> some View {
        VStack(alignment: .leading, spacing: theme.gap / 2) {
            HStack(alignment: .center, spacing: theme.gap / 2) {
                Text("Library")
                    .font(theme.font(.title).weight(.bold))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .accessibilityAddTraits(.isHeader)
                Spacer(minLength: 0)
                HStack(spacing: theme.gap / 2) {
                    if let library = library(for: current) {
                        pinButton(for: library)
                    }
                    ServerSwitcherMenu(floatingPill: true)
                }
                .multiplexGlassGroup()
            }
            .padding(.horizontal, theme.edgeInset)
            // Trailing margin clears the right-edge fade so the last section never crowds the edge.
            let fadeWidth = theme.gap * 1.5
            ScrollView(.horizontal) {
                HStack(spacing: theme.gap) {
                    ForEach(available, id: \.self) { destination in
                        segment(destination, isSelected: destination == current)
                    }
                }
            }
            .scrollIndicators(.hidden)
            .contentMargins(.leading, theme.edgeInset, for: .scrollContent)
            .contentMargins(.trailing, theme.edgeInset + fadeWidth, for: .scrollContent)
            .mask {
                HStack(spacing: 0) {
                    Rectangle()
                    LinearGradient(
                        colors: [theme.palette.canvas.color, theme.palette.canvas.color.opacity(0)],
                        startPoint: .leading,
                        endPoint: .trailing
                    )
                    .frame(width: fadeWidth)
                }
            }
        }
        .padding(.top, theme.gap / 2)
        // Posters scroll beneath the glass; the fade holds through the bare section names.
        .background {
            MultiplexTopEdgeScrim(opacity: MultiplexTokens.Primitive.heroScrimOpacity, coversHeader: true)
        }
    }

    /// Pins or unpins the active library in Plex, synced to every Plex client's sidebar.
    private func pinButton(for library: Library) -> some View {
        let isPinned = app.isLibraryPinned(library)
        let isSaving = app.pinChangeInFlight.map { $0 == app.pinIdentity(for: library) } ?? false
        let title = library.section.title
        let label: String = isPinned ? "Unpin \(title) in Plex" : "Pin \(title) in Plex"
        let state: String = isSaving ? "Saving" : (isPinned ? "Pinned" : "Not pinned")
        return Button {
            Task { await app.togglePinnedLibrary(library) }
        } label: {
            HStack(spacing: theme.gap / 4) {
                Image(systemName: isPinned ? "pin.slash" : "pin")
                    .font(theme.font(.overline).weight(.semibold))
                    .foregroundStyle(theme.palette.textSecondary.color)
                Text(isPinned ? "Unpin" : "Pin")
                    .lineLimit(1)
            }
            .font(theme.font(.overline).weight(.semibold))
            .foregroundStyle(theme.palette.textPrimary.color)
            .padding(.horizontal, theme.gap * 0.6)
            .frame(minHeight: theme.headerControlHeight)
            .multiplexGlass(in: Capsule(), interactive: true)
            .opacity(isSaving ? MultiplexTokens.Primitive.sheetScrimOpacity : 1)
            .contentShape(Capsule())
        }
        .multiplexPressStyle()
        .disabled(app.pinChangeInFlight != nil)
        .accessibilityLabel(label)
        .accessibilityValue(state)
    }

    private func segment(_ destination: LibraryDestination, isSelected: Bool) -> some View {
        Button {
            withAnimation(reduceMotion ? MultiplexMotion.reducedMotionFade() : MultiplexMotion.transition) {
                selection = destination
            }
        } label: {
            let indicatorHeight = CGFloat(theme.capabilities.minStrokePx) * 2
            Text(destination.title)
                .font(theme.font(.caption).weight(isSelected ? .semibold : .medium))
                .foregroundStyle(isSelected ? theme.palette.textPrimary.color : theme.palette.textTertiary.color)
                .fixedSize()
                .padding(.bottom, theme.gap / 3 + indicatorHeight)
                .overlay(alignment: .bottom) {
                    if isSelected {
                        Capsule()
                            .fill(theme.palette.textPrimary.color)
                            .frame(height: indicatorHeight)
                            .matchedGeometryEffect(id: "library-indicator", in: indicatorNamespace)
                    }
                }
                .contentShape(Rectangle())
        }
        .multiplexPressStyle()
        .accessibilityAddTraits(isSelected ? .isSelected : [])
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

/// Content for one library destination; shared by the Library tab and Home shelf drill-ins.
/// With `browse`, a single library also shows its section hubs, collections and playlists.
struct LibraryDestinationContent: View {
    let destination: LibraryDestination
    let reveal: (MediaItem) -> Void
    var browse: ((CuratedList) -> Void)? = nil

    var body: some View {
        switch destination {
        case let .section(section):
            if let kind = MediaKind(sectionType: section.type) {
                if kind == .photos {
                    PhotosView(embedded: true, sectionKey: section.key, onOpenAlbum: reveal)
                } else {
                    LibraryGrid(kind: kind, section: section, reveal: reveal, browse: browse)
                }
            }
        case .movies:
            LibraryGrid(kind: .movies, reveal: reveal)
        case .tv:
            LibraryGrid(kind: .tv, reveal: reveal)
        case .music:
            LibraryGrid(kind: .music, reveal: reveal)
        case .liveTV:
            LiveTVView(embedded: true)
        case .photos:
            PhotosView(embedded: true, onOpenAlbum: reveal)
        case .downloads:
            DownloadsView(embedded: true)
        }
    }
}

/// Poster grid for every library of one kind: three crisp posters across on compact iPhones,
/// adaptive poster columns on iPad and Apple TV. Multiple libraries get quiet section headers.
/// A compact item count and sort menu (Recently Added by default, like Web and Desktop) lead.
/// With `section`, only that one library is shown.
struct LibraryGrid: View {
    let kind: MediaKind
    var section: LibrarySection?
    let reveal: (MediaItem) -> Void
    var browse: ((CuratedList) -> Void)? = nil
    @State private var sort = LibrarySort.recentlyAdded
    @State private var curation = SectionCuration()
    @State private var inviteItem: MediaItem?
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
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
        let libraries = app.libraries(of: kind).filter { section == nil || $0.section.key == section?.key }
        let shape = ItemTile.shape(for: kind)
        let tileWidth = isCompact ? theme.compactGridPosterWidth : theme.posterWidth
        let spacing = isCompact ? theme.compactGap : theme.gap
        let columns: [GridItem] = isCompact
            ? Array(
                repeating: GridItem(.fixed(tileWidth), spacing: spacing, alignment: .top),
                count: MultiplexTheme.compactPostersPerRow
            )
            : [GridItem(.adaptive(minimum: tileWidth), spacing: spacing, alignment: .top)]

        ScrollView {
            LazyVStack(alignment: .leading, spacing: theme.gap) {
                if let browse, section != nil {
                    SectionCurationShelves(
                        curation: curation,
                        playlists: kind.playlistKind.map { app.playlists(of: $0) } ?? [],
                        reveal: reveal,
                        browse: browse,
                        invite: { inviteItem = $0 },
                        onChange: { await loadCuration() }
                    )
                }
                Group {
                    if !libraries.isEmpty {
                        sortBar(itemCount: libraries.reduce(0) { $0 + $1.items.count })
                    }
                    ForEach(libraries) { library in
                        VStack(alignment: .leading, spacing: theme.gap / 2) {
                            if libraries.count > 1 {
                                Text(library.section.title)
                                    .font(theme.font(.body).weight(.bold))
                                    .foregroundStyle(theme.palette.textPrimary.color)
                                    .accessibilityAddTraits(.isHeader)
                            }
                            LazyVGrid(columns: columns, alignment: .leading, spacing: theme.gap * 0.75) {
                                ForEach(sort.sorted(library.items)) { item in
                                    ItemTile(item: item, shape: shape, width: isCompact ? tileWidth : nil) {
                                        reveal(item)
                                    }
                                    .mediaItemMenu(item, details: { reveal(item) }, invite: { inviteItem = item })
                                }
                            }
                        }
                    }
                    if libraries.isEmpty {
                        Text(emptyMessage)
                            .font(theme.font(.body))
                            .foregroundStyle(theme.palette.textSecondary.color)
                    }
                }
                // Group applies the inset to each row; shelves above bring their own.
                .padding(.horizontal, theme.edgeInset)
            }
            .padding(.top, theme.gap)
            .padding(.bottom, theme.gap / 2)
        }
        .refreshable { await app.refresh() }
        .navigationTitle(section?.title ?? kind.label)
        .task(id: section?.key) { await loadCuration() }
        .multiplexSheet(isPresented: Binding(get: { inviteItem != nil }, set: { if !$0 { inviteItem = nil } })) {
            if let item = inviteItem {
                WatchTogetherInviteSheet(item: item, dismiss: { inviteItem = nil })
                    .environment(app)
            }
        }
    }

    /// Section hubs and collections are optional extras: a server without them shows the grid alone.
    private func loadCuration() async {
        guard browse != nil, let section else { return }
        let hubs = await app.sectionHubs(for: section)
        let collections = await app.collections(in: section)
        curation = SectionCuration(hubs: hubs, collections: collections)
    }

    private var emptyMessage: String {
        let server = app.server?.name ?? "this server"
        if let section { return "\(section.title) is not on \(server) anymore." }
        return "No \(kind.label) libraries on \(server)."
    }

    private func sortBar(itemCount: Int) -> some View {
        HStack(alignment: .firstTextBaseline, spacing: theme.gap / 2) {
            Text(MediaFormat.itemCount(itemCount))
                .font(theme.font(.caption).monospacedDigit())
                .foregroundStyle(theme.palette.textSecondary.color)
            Spacer(minLength: 0)
            Menu {
                Picker("Sort", selection: $sort) {
                    ForEach(LibrarySort.allCases, id: \.self) { option in
                        Text(option.label).tag(option)
                    }
                }
            } label: {
                HStack(spacing: theme.gap / 4) {
                    Text(sort.label)
                    Image(systemName: "chevron.down")
                        .font(theme.font(.overline).weight(.semibold))
                }
                .font(theme.font(.caption).weight(.semibold))
                .foregroundStyle(theme.palette.textPrimary.color)
                .contentShape(Rectangle())
            }
            .accessibilityLabel("Sort by \(sort.label)")
        }
    }
}
#endif
