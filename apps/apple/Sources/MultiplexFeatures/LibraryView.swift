#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Library tab: the last library used, under a title that switches libraries across servers, with Live TV and
/// Downloads beside it.
struct LibraryView: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        let ref = app.currentLibrary
        Group {
            if app.isWaiting {
                waiting
            } else if let ref, let server = app.servers.first(where: { $0.machineIdentifier == ref.server }) {
                if server.machineIdentifier != app.server?.machineIdentifier {
                    // The current server has no libraries, so another one's open instead.
                    waiting.task { app.openLibrary(ref) }
                } else if case .liveTV = ref {
                    LiveTVView().libraryHeader(title: MediaKind.liveTV.label, detail: server.name)
                } else if let section = app.section(for: ref) {
                    SectionView(section: section, server: server, app: app)
                        .id(ref)
                }
            } else {
                noLibraries
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
        .navigationTitle("Library")
        .toolbar(.hidden, for: .navigationBar)
    }

    /// A library before anybody knows which one it is.
    private var waiting: some View {
        ScrollView { SkeletonShelves().padding(.vertical, theme.gap / 2) }
            .modifier(LibraryHeader(title: nil, detail: nil) { LibraryTabsSkeleton() })
    }

    @ViewBuilder private var noLibraries: some View {
        // Nobody can say what a server has that is away.
        if app.watch.away != nil {
            PageFailure(problem: nil) { app.viewerAsks() }.modifier(NoticesOnTop())
        } else if app.serverLibraries.contains(where: { $0.load == .loading }) {
            waiting
        } else if app.isServerInUse, let server = app.server {
            nothing("No libraries could be listed on \(server.name). Stop what is playing, or leave the room, to browse your other servers.")
        } else {
            nothing("No libraries on your Plex servers yet. Add one in Plex and it shows up here.")
        }
    }

    private func nothing(_ why: String) -> some View {
        Text(why)
            .font(theme.font(.caption))
            .foregroundStyle(theme.palette.textSecondary.color)
            .padding(theme.edgeInset)
            .modifier(NoticesOnTop())
    }
}

/// For the moments a library page has no header to put them under.
private struct NoticesOnTop: ViewModifier {
    func body(content: Content) -> some View {
        content.safeAreaInset(edge: .top, spacing: 0) { PageNotices() }
    }
}

/// The library's name, which opens the library switcher, over its tabs. The name goes away with what scrolls
/// under it, and the tabs stay.
private struct LibraryHeader<Tabs: View>: ViewModifier {
    /// `nil` while nobody knows it.
    let title: String?
    let detail: String?
    @ViewBuilder let tabs: () -> Tabs
    @State private var scrolled: CGFloat = 0
    @State private var nameHeight: CGFloat = 0
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    /// More than any name is tall: how far a page is scrolled beyond that changes nothing here.
    private nonisolated static var farthest: CGFloat { 400 }

    func body(content: Content) -> some View {
        let gone = min(scrolled, nameHeight)
        content
            .onScrollGeometryChange(for: CGFloat.self) { scroll in
                min(max(0, scroll.contentOffset.y + scroll.contentInsets.top), Self.farthest)
            } action: { _, now in
                scrolled = now
            }
            // As tall as ever for what scrolls, or the page would jump under the finger.
            .safeAreaInset(edge: .top, spacing: 0) {
                VStack(spacing: 0) {
                    VStack(alignment: .leading, spacing: 0) {
                        HStack(spacing: theme.gap / 4) {
                            name.frame(maxWidth: .infinity, alignment: .leading)
                            places
                        }
                        .padding(.horizontal, theme.edgeInset)
                            .onGeometryChange(for: CGFloat.self) { $0.size.height } action: { nameHeight = $0 }
                            .opacity(1 - Double(gone / max(nameHeight, 1)))
                        tabs()
                    }
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .background { theme.palette.canvas.color.ignoresSafeArea(edges: .top) }
                    PageNotices()
                }
                .offset(y: -gone)
            }
    }

    @ViewBuilder private var name: some View {
        Group {
            if let title, let detail {
                Button { app.router.sheet = .libraries } label: {
                    VStack(alignment: .leading, spacing: 0) {
                        HStack(spacing: theme.gap / 3) {
                            Text(title)
                                .font(theme.font(.title).weight(.bold))
                                .foregroundStyle(theme.palette.textPrimary.color)
                                .lineLimit(theme.dynamicTypeSize.isAccessibilitySize ? 2 : 1)
                                .multilineTextAlignment(.leading)
                            Image(systemName: "chevron.down")
                                // As large as its circle allows, however large the words are.
                                .font(.system(size: theme.size(.overline), weight: .bold))
                                .foregroundStyle(theme.palette.textPrimary.color)
                                .frame(width: theme.size(.title), height: theme.size(.title))
                                .background(theme.palette.surface3.color, in: Circle())
                        }
                        Text(detail)
                            .font(theme.font(.overline))
                            .foregroundStyle(theme.palette.textSecondary.color)
                            .lineLimit(1)
                    }
                    .contentShape(Rectangle())
                }
                .multiplexPressStyle()
                .accessibilityLabel("\(title), \(detail)")
                .accessibilityHint("Switches library")
                .accessibilityAddTraits(.isHeader)
            } else {
                VStack(alignment: .leading, spacing: 0) {
                    SkeletonLine(font: theme.font(.title).weight(.bold), width: theme.posterWidth)
                    SkeletonLine(font: theme.font(.overline), width: theme.posterWidth * 0.6)
                }
                .accessibilityHidden(true)
            }
        }
    }

    /// Live TV and Downloads, which belong to no library.
    @ViewBuilder private var places: some View {
        if app.hasLiveTV, app.currentLibrary?.isLiveTV != true {
            place(MediaKind.liveTV.label, MediaKind.liveTV.systemImage, .liveTV)
        }
        place(AppleScreenCopy.downloads, "arrow.down.circle", .downloads)
    }

    private func place(_ title: String, _ symbol: String, _ route: AppRoute) -> some View {
        Button { app.router.show(route) } label: {
            Image(systemName: symbol)
                .font(.system(size: theme.size(.body), weight: .medium))
                .foregroundStyle(theme.palette.textPrimary.color)
                .frame(width: 44, height: 44)
                .contentShape(Rectangle())
        }
        .multiplexPressStyle()
        .accessibilityLabel(title)
    }
}

extension AppModel {
    /// Whether the current server is known to have channels.
    var hasLiveTV: Bool { !channels.isEmpty || serverLibraries.first { $0.id == server?.machineIdentifier }?.hasLiveTV == true }
}

extension LibraryRef {
    fileprivate var isLiveTV: Bool { if case .liveTV = self { true } else { false } }
}

extension View {
    /// The name of a library without tabs over its page.
    fileprivate func libraryHeader(title: String, detail: String) -> some View {
        modifier(LibraryHeader(title: title, detail: detail) { EmptyView() })
    }
}

/// One library section: its header with the five tabs, and the tab being shown.
private struct SectionView: View {
    let section: LibrarySection
    let server: VerifiedServer
    @State private var model: LibraryModel
    @State private var hasOpened = false
    @State private var scrollPosition = ScrollPosition(edge: .top)
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    init(section: LibrarySection, server: VerifiedServer, app: AppModel) {
        self.section = section
        self.server = server
        _model = State(initialValue: app.openLibrary(of: section))
    }

    var body: some View {
        ScrollView {
            content(model)
                .padding(.vertical, theme.gap / 2)
        }
        .scrollPosition($scrollPosition)
        .onChange(of: model.tab) { scrollPosition.scrollTo(edge: .top) }
        .cardsWaitWhileMoving()
        .refreshable { await model.refresh() }
        .modifier(LibraryHeader(title: section.title, detail: server.name) { LibraryTabs(model: model) })
        .task {
            guard !hasOpened else { return }
            hasOpened = true
            await model.reopened()
        }
        .task(id: model.tab) { await model.load(model.tab) }
        .onChange(of: app.libraryRevision) { Task { await model.refresh() } }
        .onChange(of: app.serverReturns) { Task { await model.serverReturned() } }
    }

    @ViewBuilder private func content(_ model: LibraryModel) -> some View {
        switch model.tab {
        case .recommended:
            loaded(model.hubs, isEmpty: \.isEmpty, tab: .recommended, skeleton: { SkeletonShelves(shape: .of(section)) }) { hubs in
                LazyVStack(alignment: .leading, spacing: theme.gap * 1.6) {
                    ForEach(hubs) { HubShelf(hub: $0) }
                }
            }
        case .library:
            VStack(alignment: .leading, spacing: theme.gap / 2) {
                LibraryControls(model: model)
                PagedGrid(pages: model.pages, expected: .of(section), emptyMessage: LibraryTab.library.emptyMessage, loadMore: model.loadPage)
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
            loaded(model.categories, isEmpty: \.isEmpty, tab: .categories, skeleton: { CategoryGrid(categories: nil, columns: columns) { _ in } }) { categories in
                CategoryGrid(categories: categories, columns: columns) { app.router.push(.category(section, $0)) }
            }
        }
    }

    private var columns: [GridItem] { [GridItem(.adaptive(minimum: theme.posterWidth * 1.5), spacing: theme.gap)] }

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
            PageFailure(problem: problem) { Task { await model.load(tab) } }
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

/// Recommended, Library, Collections, Playlists, Categories: words, with a line under the open one.
private struct LibraryTabs: View {
    let model: LibraryModel
    @State private var overflow = Overflow()
    @Namespace private var line
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    var body: some View {
        ScrollViewReader { scroller in
            ScrollView(.horizontal) {
                HStack(spacing: 0) {
                    ForEach(LibraryTab.allCases, id: \.self) { tab in
                        button(tab).id(tab)
                    }
                }
            }
            .contentMargins(.horizontal, theme.edgeInset - LibraryTabPlace.side(theme), for: .scrollContent)
            .scrollIndicators(.hidden)
            .onScrollGeometryChange(for: Overflow.self) { scroll in
                Overflow(
                    before: scroll.contentOffset.x + scroll.contentInsets.leading > 1,
                    after: scroll.contentOffset.x + scroll.containerSize.width < scroll.contentSize.width + scroll.contentInsets.trailing - 1
                )
            } action: { _, now in
                overflow = now
            }
            .mask { fade }
            .onAppear { scroller.scrollTo(model.tab, anchor: .center) }
            .onChange(of: model.tab) { _, tab in
                withAnimation(reduceMotion ? nil : MultiplexMotion.transition) { scroller.scrollTo(tab, anchor: .center) }
            }
        }
        .modifier(LibraryTabPlace())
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
            withAnimation(reduceMotion ? nil : MultiplexMotion.transition) { model.tab = tab }
        } label: {
            Text(tab.label)
                .font(LibraryTabPlace.font(theme))
                .foregroundStyle(isSelected ? theme.palette.textPrimary.color : theme.palette.textSecondary.color)
                .frame(minHeight: 44)
                .overlay(alignment: .bottom) {
                    if isSelected {
                        Capsule()
                            .fill(theme.palette.textPrimary.color)
                            .frame(height: CGFloat(MultiplexTokens.Focus.outlineWidthPx))
                            .matchedGeometryEffect(id: "line", in: line)
                    }
                }
                .padding(.horizontal, LibraryTabPlace.side(theme))
                .contentShape(Rectangle())
        }
        .multiplexPressStyle()
        .accessibilityAddTraits(isSelected ? .isSelected : [])
    }
}

/// The row tabs stand in, on a hairline, which their skeleton shares.
private struct LibraryTabPlace: ViewModifier {
    @Environment(\.multiplexTheme) private var theme

    /// Half of what is between two words, all of which can be pressed.
    static func side(_ theme: MultiplexTheme) -> CGFloat { theme.gap * 0.65 }
    static func font(_ theme: MultiplexTheme) -> Font { theme.font(.caption).weight(.semibold) }

    func body(content: Content) -> some View {
        content.background(alignment: .bottom) { theme.hairlineColor.frame(height: CGFloat(theme.capabilities.minStrokePx)) }
    }
}

private struct LibraryTabsSkeleton: View {
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        HStack(spacing: LibraryTabPlace.side(theme) * 2) {
            ForEach(LibraryTab.allCases, id: \.self) { tab in
                Text(tab.label)
                    .font(LibraryTabPlace.font(theme))
                    .fixedSize()
                    .hidden()
                    .overlay { SkeletonBlock().padding(.vertical, theme.gap / 6) }
            }
        }
        .frame(minHeight: 44)
        .padding(.leading, theme.edgeInset)
        .frame(minWidth: 0, maxWidth: .infinity, alignment: .leading)
        .clipped()
        .modifier(LibraryTabPlace())
        .accessibilityHidden(true)
    }
}

/// Type, filter, sort and count, from what the server offers for this library.
struct LibraryControls: View {
    let model: LibraryModel
    /// Not on a page that is a filter itself.
    var hasFilters = true
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        let type = model.activeType
        HStack(spacing: theme.gap / 2) {
            ScrollView(.horizontal) {
                HStack(spacing: theme.gap / 2) {
                    if hasFilters, model.types.count > 1 {
                        chip(type?.title ?? "Type", trailing: "chevron.down") {
                            ForEach(model.types) { option in
                                Toggle(option.title, isOn: choice(option.number == model.query.typeNumber) {
                                    model.setQuery(model.query.selecting(type: option))
                                    Task { await model.loadValues() }
                                })
                            }
                        }
                    }
                    if hasFilters, let type, !type.filters.isEmpty {
                        chip(model.query.isFiltered ? "Filtered" : "All", trailing: "chevron.down") { filterMenu(type) }
                    }
                    if let type, !type.sorts.isEmpty { sortMenu(type) }
                    if model.types.isEmpty, model.pages.total == nil {
                        ForEach(0..<(hasFilters ? 2 : 1), id: \.self) { _ in
                            SkeletonBlock(width: theme.gap * 4, height: theme.headerControlHeight).clipShape(Capsule())
                        }
                    }
                }
                .frame(minHeight: theme.headerControlHeight)
            }
            .scrollIndicators(.hidden)
            .scrollBounceBehavior(.basedOnSize, axes: .horizontal)
            .contentMargins(.leading, theme.edgeInset, for: .scrollContent)
            if let total = model.pages.total, total > 0 {
                Text("\(total)")
                    .font(theme.font(.overline).monospacedDigit())
                    .foregroundStyle(theme.palette.textSecondary.color)
                    .accessibilityLabel(MediaFormat.itemCount(total))
            }
        }
        .padding(.trailing, theme.edgeInset)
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
        let name = "Sort by \(active?.title ?? "Title"), \(model.query.descending ? "descending" : "ascending")"
        return chip(active?.title ?? "Title", leading: arrow, name: name) {
            ForEach(type.sorts) { sort in
                Button {
                    model.setQuery(model.query.choosing(sort: sort))
                } label: {
                    if sort.key == active?.key { Label(sort.title, systemImage: arrow) } else { Text(sort.title) }
                }
            }
        }
    }

    /// Words that open a menu, which lies over them unseen: as its label they would be cut to the width of the words
    /// before for as long as the menu takes to close.
    private func chip(
        _ text: String, leading: String? = nil, trailing: String? = nil, name: String? = nil, @ViewBuilder menu: () -> some View
    ) -> some View {
        HStack(spacing: theme.gap / 4) {
            if let leading { symbol(leading) }
            Text(text)
                .font(theme.font(.overline).weight(.medium))
                .foregroundStyle(theme.palette.textPrimary.color)
            if let trailing { symbol(trailing) }
        }
        .fixedSize()
        .padding(.horizontal, theme.gap * 0.65)
        .frame(minHeight: theme.headerControlHeight)
        .overlay { Capsule().strokeBorder(theme.hairlineColor, lineWidth: CGFloat(theme.capabilities.minStrokePx)) }
        .accessibilityHidden(true)
        .overlay {
            Menu(content: menu) { Color.clear.contentShape(Capsule()) }
                .accessibilityLabel(name ?? text)
        }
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

/// Categories as tiles, or what stands for them while they are `nil`.
struct CategoryGrid: View {
    let categories: [LibraryCategory]?
    var look = CategoryName.Look.middle
    let columns: [GridItem]
    /// How many stand there meanwhile; `nil` fills the page.
    var expected: Int?
    let open: (LibraryCategory) -> Void
    @Environment(\.multiplexTheme) private var theme

    private static var aspect: CGFloat { CGFloat(MultiplexTokens.Primitive.tileStill.ratio) }

    var body: some View {
        let grid = LazyVGrid(columns: columns, spacing: columns.first?.spacing) {
            if let categories {
                ForEach(categories) { category in CategoryTile(category: category, look: look) { open(category) } }
            } else {
                ForEach(0..<(expected ?? filling), id: \.self) { _ in SkeletonBlock().aspectRatio(Self.aspect, contentMode: .fit) }
            }
        }
        .padding(.horizontal, theme.edgeInset)
        if categories == nil { grid.modifier(SkeletonLabel()).gap() } else { grid }
    }

    /// Enough for any number of columns: none is narrower than a poster.
    private var filling: Int {
        let across = max(1, Int(theme.viewportWidth / theme.posterWidth))
        return across * Skeletons.rows(filling: theme.viewportHeight, rowHeight: theme.posterWidth * 1.5 / Self.aspect)
    }
}

/// A category's name on its art.
private struct CategoryTile: View {
    let category: LibraryCategory
    let look: CategoryName.Look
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
                .overlay { CategoryName(title: category.title, look: look) }
                .clipShape(RoundedRectangle(cornerRadius: theme.tileRadius))
        }
        .multiplexTileStyle()
        .accessibilityLabel(category.title)
        .accessibilityHint("Shows everything in \(category.title)")
    }
}
#endif

#if os(iOS) || os(tvOS)
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// The name of a category on its picture, which is dark enough there for white words on a white one.
struct CategoryName: View {
    enum Look {
        /// On a large tile of the Categories tab.
        case middle
        /// At the foot of a small one, which leaves the picture as it is above.
        case foot
    }

    let title: String
    let look: Look
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        let dark = MultiplexTokens.dark.canvas.color
        switch look {
        case .middle:
            dark.opacity(MultiplexTokens.Primitive.sheetScrimOpacity * 0.75)
                .overlay { name.font(middleFont).multilineTextAlignment(.center) }
        case .foot:
            name
                .font(theme.font(.caption).weight(.bold))
                .lineLimit(2)
                .minimumScaleFactor(0.8)
                .multilineTextAlignment(.leading)
                .padding(.top, theme.gap)
                .frame(maxWidth: .infinity, alignment: .leading)
                // As tall as the words need it, however many lines they take.
                .background {
                    let strong = MultiplexTokens.Primitive.heroScrimOpacity
                    LinearGradient(
                        stops: [
                            .init(color: dark.opacity(0), location: 0),
                            .init(color: dark.opacity(strong * 0.7), location: 0.45),
                            .init(color: dark.opacity(strong), location: 1),
                        ],
                        startPoint: .top, endPoint: .bottom
                    )
                }
                .frame(maxHeight: .infinity, alignment: .bottom)
        }
    }

    private var name: some View {
        Text(title)
            .foregroundStyle(MultiplexTokens.dark.textPrimary.color)
            .padding(theme.gap * 0.6)
    }

    private var middleFont: Font {
        #if os(tvOS)
        theme.font(.title)
        #else
        theme.font(.body).weight(.semibold)
        #endif
    }
}
#endif
