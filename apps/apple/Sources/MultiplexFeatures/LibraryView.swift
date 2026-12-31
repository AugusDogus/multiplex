#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Library tab: the last library used, under a title that switches libraries across servers.
struct LibraryView: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        let ref = app.currentLibrary
        Group {
            if ref == .downloads {
                DownloadsView()
                    .safeAreaInset(edge: .top, spacing: 0) { LibraryHeader(title: "Downloads", subtitle: "On this device") }
            } else if let ref, let server = app.servers.first(where: { $0.machineIdentifier == ref.server }) {
                if server.machineIdentifier != app.server?.machineIdentifier {
                    // The current server has no libraries, so another one's open instead.
                    SkeletonGrid().task { app.openLibrary(ref) }.modifier(NoticesOnTop())
                } else if case .liveTV = ref {
                    LiveTVView(embedded: true)
                        .safeAreaInset(edge: .top, spacing: 0) { LibraryHeader(title: MediaKind.liveTV.label, subtitle: server.name) }
                } else if let section = app.section(for: ref) {
                    SectionView(section: section, server: server)
                        .id(ref)
                }
            } else {
                noLibraries.modifier(NoticesOnTop())
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
        .navigationTitle("Library")
        .toolbar(.hidden, for: .navigationBar)
    }

    @ViewBuilder private var noLibraries: some View {
        // Nobody can say what a server has that is away.
        if app.watch.away != nil {
            PageFailure(problem: nil) { app.viewerAsks() }
        } else if app.serverLibraries.contains(where: { $0.load == .loading }) {
            SkeletonGrid().padding(.top, theme.gap)
        } else if app.isServerInUse, let server = app.server {
            Text("No libraries could be listed on \(server.name). Stop what is playing, or leave the room, to browse your other servers.")
                .font(theme.font(.caption))
                .foregroundStyle(theme.palette.textSecondary.color)
                .padding(theme.edgeInset)
        } else {
            Text("No libraries on your Plex servers yet. Add one in Plex and it shows up here.")
                .font(theme.font(.caption))
                .foregroundStyle(theme.palette.textSecondary.color)
                .padding(theme.edgeInset)
        }
    }
}

/// For the moments a library page has no header to put them under.
private struct NoticesOnTop: ViewModifier {
    func body(content: Content) -> some View {
        content.safeAreaInset(edge: .top, spacing: 0) { PageNotices() }
    }
}

/// The library's name and server, which open the library switcher, and its tabs beside them, or below
/// where large text needs the whole width.
private struct LibraryHeader<Tabs: View>: View {
    let title: String
    let subtitle: String
    @ViewBuilder let tabs: () -> Tabs
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            header
            PageNotices()
        }
    }

    private var header: some View {
        let layout = theme.dynamicTypeSize.isAccessibilitySize
            ? AnyLayout(VStackLayout(alignment: .leading, spacing: theme.gap / 4))
            : AnyLayout(HStackLayout(spacing: theme.gap * 0.7))
        return layout {
            Button { app.router.sheet = .libraries } label: {
                HStack(spacing: theme.gap / 2) {
                    VStack(alignment: .leading, spacing: 0) {
                        Text(title)
                            .font(theme.font(.caption).weight(.semibold))
                            .foregroundStyle(theme.palette.textPrimary.color)
                        Text(subtitle)
                            .font(theme.fineFont)
                            .foregroundStyle(theme.palette.textSecondary.color)
                    }
                    .lineLimit(1)
                    Image(systemName: "chevron.down")
                        .font(theme.fineFont.weight(.semibold))
                        .foregroundStyle(theme.palette.textSecondary.color)
                }
                .contentShape(Rectangle())
            }
            .multiplexPressStyle()
            .accessibilityLabel("\(title), \(subtitle)")
            .accessibilityHint("Switches library")
            .layoutPriority(1)
            tabs()
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(.leading, theme.edgeInset)
        .padding(.vertical, theme.gap / 2)
        // Posters scroll beneath; the fade holds through the bare names.
        .background { MultiplexTopEdgeScrim(opacity: MultiplexTokens.Primitive.heroScrimOpacity, coversHeader: true) }
    }
}

extension LibraryHeader where Tabs == EmptyView {
    init(title: String, subtitle: String) {
        self.init(title: title, subtitle: subtitle) { EmptyView() }
    }
}

/// One library section: its header with the five tabs, and the tab being shown.
private struct SectionView: View {
    let section: LibrarySection
    let server: VerifiedServer
    @State private var model: LibraryModel?
    @State private var scrollPosition = ScrollPosition(edge: .top)
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        ScrollView {
            if let model {
                content(model)
                    .padding(.vertical, theme.gap / 2)
            }
        }
        .scrollPosition($scrollPosition)
        .onChange(of: model?.tab) { scrollPosition.scrollTo(edge: .top) }
        .refreshable { await model?.refresh() }
        .safeAreaInset(edge: .top, spacing: 0) {
            LibraryHeader(title: section.title, subtitle: server.name) {
                if let model { LibraryTabs(model: model) }
            }
        }
        .task {
            guard model == nil else { return }
            let opened = app.openLibrary(of: section)
            model = opened
            await opened.reopened()
        }
        .task(id: model?.tab) {
            if let model { await model.load(model.tab) }
        }
        .onChange(of: app.libraryRevision) { Task { await model?.refresh() } }
        .onChange(of: app.serverReturns) { Task { await model?.serverReturned() } }
    }

    @ViewBuilder private func content(_ model: LibraryModel) -> some View {
        switch model.tab {
        case .recommended:
            loaded(model.hubs, isEmpty: \.isEmpty, tab: .recommended, skeleton: { shelves }) { hubs in
                LazyVStack(alignment: .leading, spacing: theme.gap * 1.6) {
                    ForEach(hubs) { HubShelf(hub: $0) }
                }
            }
        case .library:
            VStack(alignment: .leading, spacing: theme.gap / 2) {
                LibraryControls(model: model)
                PagedGrid(pages: model.pages, emptyMessage: LibraryTab.library.emptyMessage, loadMore: model.loadPage)
            }
        case .collections:
            loaded(model.collections, isEmpty: \.isEmpty, tab: .collections, skeleton: { SkeletonGrid() }) { collections in
                CuratedGrid(items: collections) { collection, width in
                    CuratedCard(
                        title: collection.title,
                        subtitle: collection.childCount.map(MediaFormat.itemCount),
                        artworkPath: collection.thumb ?? collection.art,
                        width: width
                    ) { app.router.push(.curated(.collection(collection))) }
                }
            }
        case .playlists:
            loaded(model.playlists, isEmpty: \.isEmpty, tab: .playlists, skeleton: { SkeletonGrid() }) { playlists in
                CuratedGrid(items: playlists) { playlist, width in
                    CuratedCard(
                        title: playlist.title,
                        subtitle: playlist.leafCount.map(MediaFormat.itemCount),
                        artworkPath: playlist.composite ?? playlist.thumb,
                        width: width
                    ) { app.router.push(.curated(.playlist(playlist))) }
                }
            }
        case .categories:
            loaded(model.categories, isEmpty: \.isEmpty, tab: .categories, skeleton: { SkeletonGrid() }) { categories in
                LazyVGrid(columns: [GridItem(.adaptive(minimum: theme.posterWidth * 1.5), spacing: theme.gap)], spacing: theme.gap) {
                    ForEach(categories) { category in
                        CategoryTile(category: category) { model.open(category) }
                    }
                }
                .padding(.horizontal, theme.edgeInset)
            }
        }
    }

    private var shelves: some View {
        VStack(spacing: theme.gap * 1.6) {
            SkeletonShelf()
            SkeletonShelf()
        }
    }

    @ViewBuilder private func loaded<Value: Sendable>(
        _ state: Loadable<Value>,
        isEmpty: (Value) -> Bool,
        tab: LibraryTab,
        @ViewBuilder skeleton: @escaping () -> some View,
        @ViewBuilder content: (Value) -> some View
    ) -> some View {
        switch state {
        case .loading:
            skeleton()
        case let .failed(problem):
            PageFailure(problem: problem) { Task { await model?.load(tab) } }
        case let .loaded(value) where isEmpty(value):
            Text(tab.emptyMessage)
                .font(theme.font(.overline))
                .foregroundStyle(theme.palette.textSecondary.color)
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(.horizontal, theme.edgeInset)
        case let .loaded(value):
            content(value)
        }
    }
}

/// Recommended, Library, Collections, Playlists, Categories.
private struct LibraryTabs: View {
    let model: LibraryModel
    @State private var overflow = Overflow()
    @Namespace private var pill
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    var body: some View {
        ScrollViewReader { scroller in
            ScrollView(.horizontal) {
                HStack(spacing: theme.gap / 4) {
                    ForEach(LibraryTab.allCases, id: \.self) { tab in
                        button(tab).id(tab)
                    }
                }
                .padding(.trailing, theme.edgeInset)
            }
            .scrollIndicators(.hidden)
            .onScrollGeometryChange(for: Overflow.self) { scroll in
                Overflow(
                    before: scroll.contentOffset.x > 1,
                    after: scroll.contentOffset.x + scroll.containerSize.width < scroll.contentSize.width - 1
                )
            } action: { _, now in
                overflow = now
            }
            .mask { fade }
            .onChange(of: model.tab) { _, tab in
                withAnimation(reduceMotion ? nil : MultiplexMotion.transition) { scroller.scrollTo(tab, anchor: .center) }
            }
        }
        .accessibilityElement(children: .contain)
        .accessibilityLabel("Library views")
    }

    /// Whether there are tabs out of view on either side.
    private struct Overflow: Equatable {
        var before = false
        var after = false
    }

    /// Tabs that go on out of view fade, instead of ending in the middle of a word.
    private var fade: some View {
        HStack(spacing: 0) {
            LinearGradient(colors: [.black.opacity(overflow.before ? 0 : 1), .black], startPoint: .leading, endPoint: .trailing)
                .frame(width: theme.gap * 1.5)
            Color.black
            LinearGradient(colors: [.black, .black.opacity(overflow.after ? 0 : 1)], startPoint: .leading, endPoint: .trailing)
                .frame(width: theme.gap * 1.5)
        }
    }

    private func button(_ tab: LibraryTab) -> some View {
        let isSelected = model.tab == tab
        return Button {
            withAnimation(reduceMotion ? MultiplexMotion.reducedMotionFade() : MultiplexMotion.transition) { model.tab = tab }
        } label: {
            Text(tab.label)
                .font(theme.font(.overline).weight(.medium))
                .foregroundStyle(isSelected ? theme.palette.textPrimary.color : theme.palette.textSecondary.color)
                .padding(.horizontal, theme.gap * 0.65)
                .frame(minHeight: theme.headerControlHeight)
                .background {
                    if isSelected {
                        let shape = RoundedRectangle(cornerRadius: theme.tileRadius)
                        shape.fill(theme.palette.surface3.color)
                            .overlay { shape.strokeBorder(theme.hairlineColor, lineWidth: CGFloat(theme.capabilities.minStrokePx)) }
                            .matchedGeometryEffect(id: "pill", in: pill)
                    }
                }
                .contentShape(Rectangle())
        }
        .multiplexPressStyle()
        .accessibilityAddTraits(isSelected ? .isSelected : [])
    }
}

/// Type, filter, sort and count, from what the server offers for this library.
private struct LibraryControls: View {
    let model: LibraryModel
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        let type = model.activeType
        HStack(spacing: theme.gap * 0.9) {
            if model.types.count > 1 {
                Menu {
                    ForEach(model.types) { option in
                        Toggle(option.title, isOn: choice(option.number == model.query.typeNumber) {
                            model.setQuery(model.query.selecting(type: option))
                            Task { await model.loadValues() }
                        })
                    }
                } label: {
                    label(type?.title ?? "Type", trailing: "chevron.down")
                }
            }
            if let type, !type.filters.isEmpty {
                Menu { filterMenu(type) } label: {
                    label(model.query.isFiltered ? "Filtered" : "All", trailing: "chevron.down")
                }
            }
            if let type, !type.sorts.isEmpty { sortMenu(type) }
            if let total = model.pages.total, total > 0 {
                Text("\(total)")
                    .font(theme.font(.overline).monospacedDigit())
                    .foregroundStyle(theme.palette.textSecondary.color)
                    .accessibilityLabel(MediaFormat.itemCount(total))
            }
            Spacer(minLength: 0)
        }
        .frame(minHeight: theme.headerControlHeight)
        .padding(.horizontal, theme.edgeInset)
    }

    @ViewBuilder private func filterMenu(_ type: LibraryType) -> some View {
        Toggle("All", isOn: choice(!model.query.isFiltered) { model.setQuery(model.query.clearingFilters()) })
        ForEach(type.filters.filter(\.isToggle)) { filter in
            Toggle(filter.title, isOn: choice(model.query.filters[filter.filter] != nil) { model.setQuery(model.query.toggling(filter)) })
        }
        Divider()
        ForEach(type.filters.filter { !$0.isToggle }) { filter in
            Menu(filter.title) {
                switch model.values[filter] {
                case let .loaded(values)? where !values.isEmpty:
                    ForEach(values) { value in
                        Toggle(value.title, isOn: choice(model.query.filters[filter.filter] == value.key) {
                            model.setQuery(model.query.toggling(filter, value: value.key))
                        })
                    }
                case .failed?:
                    Button("Try Again", systemImage: "arrow.clockwise") { Task { await model.loadValues() } }
                default:
                    Text("No options")
                }
            }
        }
    }

    private func sortMenu(_ type: LibraryType) -> some View {
        let active = type.sorts.first { $0.key == model.query.sortKey }
        let arrow = model.query.descending ? "arrow.down" : "arrow.up"
        return Menu {
            ForEach(type.sorts) { sort in
                Button {
                    model.setQuery(model.query.choosing(sort: sort))
                } label: {
                    if sort.key == active?.key { Label(sort.title, systemImage: arrow) } else { Text(sort.title) }
                }
            }
        } label: {
            label("By \(active?.title ?? "Title")", leading: arrow)
        }
        .accessibilityLabel("Sort by \(active?.title ?? "Title"), \(model.query.descending ? "descending" : "ascending")")
    }

    private func label(_ text: String, leading: String? = nil, trailing: String? = nil) -> some View {
        HStack(spacing: theme.gap / 4) {
            if let leading { symbol(leading) }
            Text(text)
                .font(theme.font(.overline).weight(.medium))
                .foregroundStyle(theme.palette.textPrimary.color)
            if let trailing { symbol(trailing) }
        }
        .fixedSize()
        .frame(minHeight: theme.headerControlHeight)
        .contentShape(Rectangle())
    }

    private func symbol(_ name: String) -> some View {
        Image(systemName: name)
            .font(theme.fineFont.weight(.semibold))
            .foregroundStyle(theme.palette.textSecondary.color)
    }

    /// Menu rows show their check through a toggle; choosing one runs `select`.
    private func choice(_ isOn: Bool, select: @escaping () -> Void) -> Binding<Bool> {
        Binding(get: { isOn }, set: { _ in select() })
    }
}

/// Grid of collections or playlists.
private struct CuratedGrid<Item: Identifiable, Card: View>: View {
    let items: [Item]
    @ViewBuilder let card: (Item, CGFloat?) -> Card
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.horizontalSizeClass) private var sizeClass

    var body: some View {
        let grid = CardLayout.grid(for: .poster, theme: theme, isCompact: CardLayout.isCompact(sizeClass))
        LazyVGrid(columns: grid.columns, alignment: .leading, spacing: theme.gap) {
            ForEach(items) { card($0, grid.width) }
        }
        .padding(.horizontal, theme.edgeInset)
    }
}

/// A category's name over its art.
private struct CategoryTile: View {
    let category: LibraryCategory
    let action: () -> Void
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale

    var body: some View {
        let aspect = MultiplexTokens.Primitive.tileStill
        Button(action: action) {
            theme.palette.surface3.color
                .aspectRatio(CGFloat(aspect.ratio), contentMode: .fit)
                .overlay {
                    Picture(url: app.artwork(category.thumb ?? category.art, width: theme.posterWidth * 2 * displayScale, aspect: aspect)) { image in
                        image.resizable().scaledToFill()
                    } placeholder: {
                        Color.clear
                    }
                }
                .overlay { MultiplexTokens.dark.canvas.color.opacity(MultiplexTokens.Primitive.sheetScrimOpacity * 0.75) }
                .overlay {
                    Text(category.title)
                        .font(theme.font(.body).weight(.semibold))
                        .foregroundStyle(MultiplexTokens.dark.textPrimary.color)
                        .multilineTextAlignment(.center)
                        .padding(theme.gap / 2)
                }
                .clipShape(RoundedRectangle(cornerRadius: theme.tileRadius))
        }
        .multiplexTileStyle()
        .accessibilityHint("Shows \(category.title) in this library")
    }
}
#endif
