#if os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// One library: Recommended, Library, Collections, Playlists and Categories, without the empty ones.
struct TVLibraryView: View {
    let ref: LibraryRef
    @State private var model: LibraryModel
    @Environment(AppModel.self) private var app

    init(ref: LibraryRef, section: LibrarySection, app: AppModel) {
        self.ref = ref
        _model = State(initialValue: LibraryModel(section: section, app: app))
    }

    var body: some View {
        // The tabs stay while what they show changes, or focus would fall off them at every switch.
        TVScreen {
            content(model)
            TVLibraryTabs(model: model)
        }
        .task {
            let current = model
            // Every tab loads now: switching never waits, and empty tabs are known and left out.
            await withTaskGroup { group in
                for tab in LibraryTab.allCases { group.addTask { await current.load(tab) } }
                group.addTask { await current.loadLetters() }
            }
        }
        .onChange(of: app.libraryRevision) { Task { await model.refresh() } }
    }

    @ViewBuilder private func content(_ model: LibraryModel) -> some View {
        switch model.tab {
        case .recommended:
            TVShelfPage(resting: model.hubs.value?.first?.items.first.map { app.spotlight(for: $0) }, isLoading: model.hubs.isLoading) {
                switch model.hubs {
                case .loading: TVSkeletonShelf()
                case let .failed(problem): LoadFailure(problem: problem) { Task { await model.load(.recommended) } }.padding(.leading, TVFrame.inset)
                case let .loaded(hubs): ForEach(hubs) { TVHubShelf(hub: $0) }
                }
            }
        case .library:
            TVLibraryGrid(model: model)
        case .collections:
            grid(model, model.collections, id: \.ratingKey) { collection in
                TVCuratedTile(
                    title: collection.title, count: collection.childCount, artworkPath: collection.thumb ?? collection.art
                ) { app.router.push(.curated(.collection(collection))) }
            }
        case .playlists:
            grid(model, model.playlists, id: \.ratingKey) { playlist in
                TVCuratedTile(
                    title: playlist.title, count: playlist.leafCount, artworkPath: playlist.composite ?? playlist.thumb
                ) { app.router.push(.curated(.playlist(playlist))) }
            }
        case .categories:
            grid(model, model.categories, id: \.key, columns: 3) { category in
                TVCategoryTile(category: category) { model.open(category) }
            }
        }
    }

    private func grid<Value: Sendable, ID: Hashable>(
        _ model: LibraryModel,
        _ state: Loadable<[Value]>,
        id: KeyPath<Value, ID>,
        columns: Int = TVFrame.gridColumns,
        @ViewBuilder tile: @escaping (Value) -> some View
    ) -> some View {
        TVGridPage(columns: columns, isLoading: state.isLoading, notice: state.failure.map { text in .failure(text) { Task { await model.load(model.tab) } } }) {
            switch state {
            case .loading: TVSkeletonCells(columns: columns)
            case .failed: EmptyView()
            case let .loaded(values): ForEach(values, id: id, content: tile)
            }
        }
    }
}

private struct TVLibraryTabs: View {
    @Bindable var model: LibraryModel

    var body: some View {
        TVTabs(tabs: tabs.map { ($0, $0.label) }, selection: $model.tab)
    }

    /// Tabs known to be empty go, except the one on screen.
    private var tabs: [LibraryTab] {
        LibraryTab.allCases.filter { tab in
            if tab == model.tab { return true }
            return switch tab {
            case .recommended: model.hubs.value?.isEmpty != true
            case .library: true
            case .collections: model.collections.value?.isEmpty == false
            case .playlists: model.playlists.value?.isEmpty == false
            case .categories: model.categories.value?.isEmpty == false
            }
        }
    }
}

/// Why a grid has nothing in it.
enum TVGridNotice {
    case message(String)
    case failure(Problem, retry: () -> Void)
}

/// A row of controls and a grid filling the rest of the screen, with room for something on its right.
struct TVGridPage<Controls: View, Trailing: View, Content: View>: View {
    var title: String?
    var columns = TVFrame.gridColumns
    var isLoading = false
    /// Shown in place of an empty grid.
    var notice: TVGridNotice?
    @ViewBuilder let controls: () -> Controls
    @ViewBuilder let trailing: () -> Trailing
    @ViewBuilder let content: () -> Content
    @State private var position = ScrollPosition(edge: .top)
    @Environment(\.multiplexTheme) private var theme

    /// On the title block's line.
    private static var controlsTop: CGFloat { TVFrame.inset }
    private static var gridTop: CGFloat { controlsTop + TVFrame.action + TVFrame.gap / 2 }

    var body: some View {
        TVPage(isTintOnly: true) { _ in
            ScrollView {
                LazyVGrid(
                    columns: Array(repeating: GridItem(.flexible(), spacing: TVFrame.gap, alignment: .top), count: columns),
                    alignment: .leading,
                    spacing: theme.gap * 1.25
                ) { content() }
                    .scrollTargetLayout()
                    .padding(.horizontal, TVFrame.inset)
            }
            // Room for the lift of a focused tile in whichever row is at the top.
            .contentMargins(.vertical, theme.gap, for: .scrollContent)
            .scrollIndicators(.hidden)
            // Rows stop whole at the top, never cut off under the controls.
            .scrollTargetBehavior(.viewAligned)
            .backToTop($position, isLoading: isLoading)
            .frame(width: TVFrame.screenWidth, height: TVFrame.screenHeight - Self.gridTop)
            // Reached from anywhere above, however few items it has.
            .focusSection()
            .padding(.top, Self.gridTop)
            Group {
                switch notice {
                case nil: EmptyView()
                case let .message(text):
                    // Focusable so that focus stays on the page and Back still works from it.
                    Text(text)
                        .font(theme.font(.caption))
                        .foregroundStyle(theme.palette.textSecondary.color)
                        .frame(maxWidth: TVFrame.copyWidth, alignment: .leading)
                        .focusable()
                        .focusEffectDisabled()
                case let .failure(problem, retry):
                    LoadFailure(problem: problem, retry: retry).frame(maxWidth: TVFrame.copyWidth)
                }
            }
            .padding(.leading, TVFrame.inset)
            .offset(y: Self.gridTop + theme.gap)
            HStack(spacing: theme.gap / 2) {
                if let title {
                    Text(title)
                        .font(theme.font(.title))
                        .foregroundStyle(theme.palette.textPrimary.color)
                        .accessibilityAddTraits(.isHeader)
                }
                controls()
            }
            .padding(.leading, TVFrame.inset)
            .frame(width: TVFrame.screenWidth, height: TVFrame.action, alignment: .leading)
            .focusSection()
            .padding(.top, Self.controlsTop)
            trailing().frame(width: TVFrame.screenWidth, alignment: .topTrailing)
        }
    }

}

extension TVGridPage where Controls == EmptyView, Trailing == EmptyView {
    init(columns: Int = TVFrame.gridColumns, isLoading: Bool = false, notice: TVGridNotice? = nil, @ViewBuilder content: @escaping () -> Content) {
        self.init(columns: columns, isLoading: isLoading, notice: notice, controls: { EmptyView() }, trailing: { EmptyView() }, content: content)
    }
}

/// Grid cells that are still loading. The first takes focus until real ones arrive.
struct TVSkeletonCells: View {
    var columns = TVFrame.gridColumns

    var body: some View {
        let aspect = columns == TVFrame.gridColumns ? MultiplexTile.Shape.poster.aspect : MultiplexTile.Shape.still.aspect
        ForEach(0..<columns * 2, id: \.self) { index in
            let block = SkeletonBlock(height: TVFrame.columnWidth(columns: columns) / CGFloat(aspect.ratio))
            if index == 0 { block.modifier(HoldsFocus()) } else { block }
        }
    }
}

/// Every item of the library, filtered and sorted, with a strip that jumps through the alphabet.
private struct TVLibraryGrid: View {
    let model: LibraryModel
    @State private var lastIndex = 0
    @FocusState private var focused: Int?

    var body: some View {
        let slots = model.slots
        let shape = slots.item(at: 0).map(MultiplexTile.Shape.hub(for:)) ?? .poster
        ScrollViewReader { scroller in
            TVGridPage(isLoading: slots.total == nil && slots.failure == nil, notice: notice) {
                TVLibraryControls(model: model)
            } trailing: {
                if model.letters.count > 1 {
                    TVLetterStrip(letters: model.letters, current: LibraryLetter.at(lastIndex, in: model.letters)) { letter in
                        scroller.scrollTo(LibraryLetter.offset(of: letter, in: model.letters), anchor: .top)
                    }
                }
            } content: {
                if slots.total == nil, notice == nil { TVSkeletonCells() }
                ForEach(0..<(slots.total ?? 0), id: \.self) { index in
                    TVItemTile(item: slots.item(at: index), shape: shape, width: Self.tileWidth, captioned: true)
                        .focused($focused, equals: index)
                        .onChange(of: focused == index) { _, now in
                            if now { withAnimation { scroller.scrollTo(index, anchor: .top) } }
                        }
                        .onAppear { Task { await model.loadPage(holding: index) } }
                }
            }
        }
        .onChange(of: focused) { _, now in
            if let now { lastIndex = now }
        }
        .task(id: model.query) { await model.loadLetters() }
    }

    private var notice: TVGridNotice? {
        if model.slots.total == 0 { return .message(LibraryTab.library.emptyMessage) }
        guard model.slots.total == nil, let failure = model.slots.failure else { return nil }
        return .failure(failure) { Task { await model.loadPage() } }
    }

    private static let tileWidth = TVFrame.columnWidth()
}

/// `#` to `Z` down the right edge: one control that Up and Down step through. Resting on a letter
/// scrolls the grid to it.
private struct TVLetterStrip: View {
    let letters: [LibraryLetter]
    /// Where the grid is, which is where stepping starts.
    let current: LibraryLetter?
    let jump: (LibraryLetter) -> Void
    @State private var chosen: LibraryLetter?
    @FocusState private var isFocused: Bool
    @Environment(\.multiplexTheme) private var theme

    private static let settle = Duration.milliseconds(300)

    var body: some View {
        let height = (TVFrame.screenHeight - TVFrame.inset - TVFrame.safe) / CGFloat(max(letters.count, 27))
        let marked = chosen ?? current
        VStack(spacing: 0) {
            ForEach(letters) { letter in
                let isMarked = isFocused && letter == marked
                Text(letter.title)
                    .font(theme.fineFont.weight(.semibold))
                    .foregroundStyle(isMarked ? theme.palette.onAccent.color : theme.palette.textSecondary.color)
                    .frame(width: height * 1.6, height: height)
                    .background(isMarked ? theme.palette.accent.color : .clear, in: Capsule())
            }
        }
        .focusable()
        .focused($isFocused)
        .focusEffectDisabled()
        .onMoveCommand { direction in
            switch direction {
            case .up: step(-1)
            case .down: step(1)
            default: break
            }
        }
        .onChange(of: isFocused) { chosen = nil }
        .task(id: chosen) {
            guard let chosen else { return }
            try? await Task.sleep(for: Self.settle)
            if !Task.isCancelled { jump(chosen) }
        }
        .padding(.top, TVFrame.inset)
        .padding(.trailing, TVFrame.safe / 2)
        .accessibilityElement()
        .accessibilityLabel("Jump to a letter")
        .accessibilityValue(marked?.title ?? "")
        .accessibilityAdjustableAction { step($0 == .increment ? 1 : -1) }
    }

    private func step(_ offset: Int) {
        guard let marked = chosen ?? current ?? letters.first, let index = letters.firstIndex(of: marked) else { return }
        chosen = letters[min(max(0, index + offset), letters.count - 1)]
    }
}

/// Type, filter, sort and count, from what the server offers for this library.
private struct TVLibraryControls: View {
    let model: LibraryModel
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        let type = model.activeType
        HStack(spacing: theme.gap / 2) {
            if model.types.count > 1 {
                Menu(type?.title ?? "Type") {
                    ForEach(model.types) { option in
                        Toggle(option.title, isOn: choice(option.number == model.query.typeNumber) {
                            model.setQuery(model.query.selecting(type: option))
                            Task { await model.loadValues() }
                        })
                    }
                }
            }
            if let type, !type.filters.isEmpty {
                Menu(model.query.isFiltered ? "Filtered" : "All") { filters(type) }
            }
            if let type, !type.sorts.isEmpty { sorts(type) }
            if let total = model.slots.total, total > 0 {
                Text(MediaFormat.itemCount(total))
                    .font(theme.font(.overline).monospacedDigit())
                    .foregroundStyle(theme.palette.textSecondary.color)
                    .padding(.leading, theme.gap / 2)
            }
        }
        .buttonStyle(TVChipStyle())
        .focusSection()
    }

    @ViewBuilder private func filters(_ type: LibraryType) -> some View {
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

    private func sorts(_ type: LibraryType) -> some View {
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
            Label(active?.title ?? "Sort", systemImage: arrow)
        }
        .accessibilityLabel("Sort by \(active?.title ?? "title")")
    }

    private func choice(_ isOn: Bool, _ choose: @escaping () -> Void) -> Binding<Bool> {
        Binding(get: { isOn }, set: { _ in choose() })
    }
}

/// Poster for a collection or playlist.
private struct TVCuratedTile: View {
    let title: String
    let count: Int?
    let artworkPath: String?
    let action: () -> Void
    @Environment(AppModel.self) private var app
    @Environment(\.displayScale) private var displayScale

    var body: some View {
        let width = TVFrame.columnWidth()
        TVTile(
            label: title,
            artwork: app.artwork(artworkPath, width: width * displayScale, aspect: MultiplexTile.Shape.poster.aspect),
            shape: .poster,
            width: width,
            caption: TVCaption(title: title, detail: count.map(MediaFormat.itemCount)),
            action: action
        )
    }
}

/// A category's name over its art.
private struct TVCategoryTile: View {
    let category: LibraryCategory
    let action: () -> Void
    @Environment(AppModel.self) private var app
    @Environment(\.displayScale) private var displayScale
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        let width = TVFrame.columnWidth(columns: 3)
        TVTile(
            label: category.title,
            artwork: app.artwork(category.art ?? category.thumb, width: width * displayScale, aspect: MultiplexTile.Shape.still.aspect),
            shape: .still,
            width: width,
            action: action
        ) {
            MultiplexTokens.dark.canvas.color.opacity(MultiplexTokens.Primitive.sheetScrimOpacity)
                .overlay {
                    Text(category.title)
                        .font(theme.font(.title))
                        .foregroundStyle(MultiplexTokens.dark.textPrimary.color)
                }
                .clipShape(RoundedRectangle(cornerRadius: theme.tileRadius))
        }
    }
}

/// A hub's full list.
struct TVHubPage: View {
    let title: String
    let key: String
    @State private var pages = PagedItems()
    @Environment(AppModel.self) private var app

    var body: some View {
        TVItemGrid(title: title, items: pages.items, isLoading: pages.total == nil, failure: pages.failure, loadMore: load)
            .task { if pages.items.isEmpty { await load() } }
    }

    private func load() async {
        await pages.loadNext { start in
            await app.fetch { ctx, server throws(PlexError) in
                try await LibraryClient.hubPage(ctx, server, key: key, start: start)
            }
        }
    }
}

/// Every item in one collection or playlist. Playlists of music play as a queue.
struct TVCuratedPage: View {
    let list: CuratedList
    @State private var items = Loadable<[MediaItem]>.loading
    @State private var confirmingDelete = false
    @Environment(AppModel.self) private var app

    var body: some View {
        TVItemGrid(
            title: list.title,
            items: items.value ?? [],
            isLoading: items.isLoading,
            failure: items.failure,
            loadMore: { if items.value == nil { await load() } }
        ) {
            if case .playlist = list {
                Button("Delete Playlist", systemImage: "trash") { confirmingDelete = true }
                    .buttonStyle(TVChipStyle())
            }
        }
        .task { await load() }
        .confirmationDialog("Delete \"\(list.title)\"?", isPresented: $confirmingDelete, titleVisibility: .visible) {
            if case let .playlist(playlist) = list {
                Button("Delete Playlist", role: .destructive) {
                    Task {
                        if await app.delete(playlist) { app.router.pop() }
                    }
                }
            }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("The playlist is removed from Plex. The items in it stay in your libraries.")
        }
    }

    private func load() async {
        let list = list
        items = Loadable(await app.fetch { ctx, server throws(PlexError) in
            switch list {
            case let .collection(collection):
                try await LibraryClient.collectionItems(ctx, server, collection: collection.ratingKey)
            case let .playlist(playlist):
                try await PlaylistClient.items(ctx, server, playlist: playlist.ratingKey)
            }
        })
    }
}

/// A titled grid of library items.
struct TVItemGrid<Controls: View>: View {
    let title: String
    let items: [MediaItem]
    let isLoading: Bool
    let failure: Problem?
    let loadMore: () async -> Void
    @ViewBuilder let controls: () -> Controls
    @FocusState private var focused: String?
    @Environment(AppModel.self) private var app

    var body: some View {
        let shape = items.first.map(MultiplexTile.Shape.hub(for:)) ?? .poster
        let columns = shape.aspect.ratio > 1.2 ? 4 : TVFrame.gridColumns
        ScrollViewReader { scroller in
            TVGridPage(title: title, columns: columns, isLoading: items.isEmpty && isLoading, notice: notice) {
                controls()
            } trailing: {
                EmptyView()
            } content: {
                if items.isEmpty, notice == nil { TVSkeletonCells() }
                ForEach(items) { item in
                    TVItemTile(
                        item: item,
                        shape: shape,
                        width: TVFrame.columnWidth(columns: columns),
                        captioned: true,
                        action: item.type == "track" ? { app.play(item, queue: items) } : nil
                    )
                    .focused($focused, equals: item.ratingKey)
                    .onChange(of: focused == item.ratingKey) { _, now in
                        if now { withAnimation { scroller.scrollTo(item.id, anchor: .top) } }
                    }
                    .onAppear {
                        if item.ratingKey == items.last?.ratingKey { Task { await loadMore() } }
                    }
                }
            }
        }
    }

    private var notice: TVGridNotice? {
        guard items.isEmpty else { return nil }
        if let failure { return .failure(failure) { Task { await loadMore() } } }
        return isLoading ? nil : .message("Nothing here yet.")
    }
}

extension TVItemGrid where Controls == EmptyView {
    init(title: String, items: [MediaItem], isLoading: Bool, failure: Problem?, loadMore: @escaping () async -> Void) {
        self.init(title: title, items: items, isLoading: isLoading, failure: failure, loadMore: loadMore) { EmptyView() }
    }
}

/// Every library on every server. A long press pins one to the sidebar.
struct TVLibrariesView: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        TVGridPage(columns: 4) {
            ForEach(app.serverLibraries) { libraries in
                Section {
                    switch libraries.load {
                    case .loading: TVSkeletonCells(columns: 4)
                    case .failed: LoadFailure(problem: "This server did not answer.") { app.reloadLibraries(on: libraries.server) }
                    case .loaded: tiles(libraries)
                    }
                } header: {
                    Text(libraries.server.name)
                        .font(theme.font(.body).weight(.bold))
                        .foregroundStyle(theme.palette.textPrimary.color)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .accessibilityAddTraits(.isHeader)
                }
            }
        }
    }

    @ViewBuilder private func tiles(_ libraries: ServerLibraries) -> some View {
        ForEach(libraries.sections) { section in
            let isPinned = app.isPinned(section, on: libraries.server)
            tile(section.title, MediaKind(sectionType: section.type)?.systemImage ?? "folder", isPinned: isPinned) {
                app.router.push(.library(.section(server: libraries.id, key: section.key)))
            }
            .contextMenu {
                Button(isPinned ? "Remove from Menu" : "Add to Menu", systemImage: isPinned ? "pin.slash" : "pin") {
                    Task { await app.togglePin(section, on: libraries.server) }
                }
                .disabled(app.pinChangeInFlight != nil)
            }
        }
        if libraries.hasLiveTV {
            tile(MediaKind.liveTV.label, MediaKind.liveTV.systemImage, isPinned: false) {
                app.openLibrary(.liveTV(server: libraries.id))
            }
        }
    }

    private func tile(_ title: String, _ symbol: String, isPinned: Bool, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            RoundedRectangle(cornerRadius: theme.tileRadius)
                .fill(theme.palette.surface2.color)
                .aspectRatio(2.4, contentMode: .fit)
                .overlay {
                    VStack(spacing: theme.gap / 2) {
                        Image(systemName: symbol).font(theme.font(.title))
                        Text(title).font(theme.font(.caption).weight(.semibold)).lineLimit(1)
                    }
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .padding(theme.gap / 2)
                }
                .overlay(alignment: .topTrailing) {
                    if isPinned {
                        Image(systemName: "pin.fill")
                            .font(theme.font(.overline))
                            .foregroundStyle(theme.palette.textSecondary.color)
                            .padding(theme.gap / 2)
                            .accessibilityLabel("In the menu")
                    }
                }
                .hoverEffect(.highlight)
        }
        .buttonStyle(.borderless)
        .accessibilityLabel(title)
    }
}
#endif
