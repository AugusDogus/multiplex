#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// One browsable section of the Library tab, also the target of Home shelf header chevrons.
enum LibraryDestination: Hashable, CaseIterable, Sendable {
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
        case .movies: .movies
        case .tv: .tv
        case .music: .music
        case .liveTV: .liveTV
        case .photos: .photos
        case .downloads: nil
        }
    }

    var title: String {
        mediaKind?.label ?? "Downloads"
    }
}

/// Library tab: a quiet text section switcher (Movies, TV Shows, Music, Live TV, Photos,
/// Downloads) over a crisp poster grid, in the spirit of Infuse and the Apple TV app.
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
            LibraryDestinationContent(destination: current, reveal: { open($0) })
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

    /// Only sections with something in them: a kind with no items (or no libraries), Live TV
    /// without channels, and Downloads with nothing downloaded are all hidden alike.
    private var availableDestinations: [LibraryDestination] {
        LibraryDestination.allCases.filter { destination in
            switch destination.mediaKind {
            case .liveTV?: !app.channels.isEmpty
            case let kind?: app.libraries(of: kind).contains { !$0.items.isEmpty }
            case nil: !app.downloads.entries.isEmpty
            }
        }
    }

    private func resolvedDestination(in available: [LibraryDestination]) -> LibraryDestination {
        if let selection, available.contains(selection) {
            return selection
        }
        return available.first ?? .downloads
    }

    private func header(available: [LibraryDestination], current: LibraryDestination) -> some View {
        VStack(alignment: .leading, spacing: theme.gap / 2) {
            HStack(alignment: .center, spacing: theme.gap / 2) {
                Text("Library")
                    .font(theme.font(.title).weight(.bold))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .accessibilityAddTraits(.isHeader)
                Spacer(minLength: 0)
                ServerSwitcherMenu(floatingPill: true)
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
        .background(theme.palette.canvas.color.ignoresSafeArea(edges: .top))
        .overlay(alignment: .bottom) {
            Rectangle()
                .fill(theme.hairlineColor)
                .frame(height: theme.hairline)
        }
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
struct LibraryDestinationContent: View {
    let destination: LibraryDestination
    let reveal: (MediaItem) -> Void

    var body: some View {
        switch destination {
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
struct LibraryGrid: View {
    let kind: MediaKind
    let reveal: (MediaItem) -> Void
    @State private var sort = LibrarySort.recentlyAdded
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
        let libraries = app.libraries(of: kind)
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
                            }
                        }
                    }
                }
                if libraries.isEmpty {
                    Text("No \(kind.label) libraries on \(app.server?.name ?? "this server").")
                        .font(theme.font(.body))
                        .foregroundStyle(theme.palette.textSecondary.color)
                }
            }
            .padding(.horizontal, theme.edgeInset)
            .padding(.vertical, theme.gap / 2)
        }
        .refreshable { await app.refresh() }
        .navigationTitle(kind.label)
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
